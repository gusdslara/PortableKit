#include "../profile.hpp"
#include "input/motion.hpp"

#include "input/steam_deck_imu.hpp"
#include "input/tilt.hpp"
#include "settings/settings.hpp"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <string>

namespace portablekit::input::motion {
namespace {

constexpr float kDegreesPerRadian = 57.29577951308232f;
// The tilt buttons change at most once per PSP frame when pressed part of the
// time (TiltControls::proportional).
constexpr std::uint64_t kPulseNs = 16'683'000u;

struct State {
    SDL_Gamepad *pad{};
    bool pad_accel{};
    bool pad_gyro{};
    bool pad_enabled{};
    std::string pad_name;
    // The device's own sensors, opened the first time they are needed.
    bool device_opened{};
    SDL_Sensor *device_accel{};
    SDL_Sensor *device_gyro{};
    std::string device_names;
    // The Steam Deck's own sensors, read beside Steam Input.
    bool deck{};

    bool on{};
    bool reading{};
    bool recenter_down{};
    tilt::RollEstimator estimator;
    tilt::Mapper mapper;
    tilt::Pulse pulse;
    tilt::Output output;
    std::uint64_t last_ns{};
    std::uint64_t pulse_ns{};
    bool pulse_down{};
    // The game's own turn of its world, from the renderer.
    bool game_roll_valid{};
    float game_roll{};
    int traced_direction{};
    std::uint64_t traced_ns{};
    // Gyro camera.
    bool gyro_on{};
    std::uint64_t gyro_ns{};
    float up[3]{0.0f, 1.0f, 0.0f};  // gravity's direction, smoothed
    // Gyro camera smoothing (gyro_turn): yaw and pitch rates, filtered.
    float gyro_rate[2]{};
    float gyro_slope[2]{};
    bool gyro_primed{};
};

State &state() {
    static State value;
    return value;
}

// <prefix>_TILT_LEVEL_FROM=device: Angle + level horizon turns the picture
// against the device, as it first did, rather than against the game.
bool level_from_device() {
    static const bool value = [] {
        const char *from = portablekit::env("TILT_LEVEL_FROM");
        return from != nullptr && std::string(from) == "device";
    }();
    return value;
}

bool trace() {
    static const bool value = portablekit::env("TRACE_PAD") != nullptr || portablekit::env("TRACE_TILT") != nullptr;
    return value;
}

std::string pad_label(SDL_Gamepad *pad) {
    const char *name = SDL_GetGamepadName(pad);
    return name != nullptr ? name : "gamepad";
}

void enable_pad_sensors(State &s, bool enable) {
    if (s.pad == nullptr || s.pad_enabled == enable) return;
    if (s.pad_accel) SDL_SetGamepadSensorEnabled(s.pad, SDL_SENSOR_ACCEL, enable);
    if (s.pad_gyro) SDL_SetGamepadSensorEnabled(s.pad, SDL_SENSOR_GYRO, enable);
    s.pad_enabled = enable;
}

// A phone's sensors, and a computer's where it has any. Opened once, when
// tilt controls are first on without a gamepad that has its own.
void open_device_sensors(State &s) {
    if (s.device_opened) return;
    s.device_opened = true;
    if (!SDL_InitSubSystem(SDL_INIT_SENSOR)) {
        std::cout << "[tilt] no sensor support: " << SDL_GetError() << std::endl;
        return;
    }
    int count = 0;
    SDL_SensorID *ids = SDL_GetSensors(&count);
    for (int i = 0; ids != nullptr && i < count; ++i) {
        const SDL_SensorType type = SDL_GetSensorTypeForID(ids[i]);
        SDL_Sensor **slot = type == SDL_SENSOR_ACCEL ? &s.device_accel : type == SDL_SENSOR_GYRO ? &s.device_gyro
                                                                                               : nullptr;
        if (slot == nullptr || *slot != nullptr) continue;
        *slot = SDL_OpenSensor(ids[i]);
        if (*slot == nullptr) {
            std::cout << "[tilt] cannot open sensor " << ids[i] << ": " << SDL_GetError() << std::endl;
            continue;
        }
        const char *name = SDL_GetSensorName(*slot);
        if (!s.device_names.empty()) s.device_names += ", ";
        s.device_names += std::string(name != nullptr ? name : "sensor") +
                          (type == SDL_SENSOR_ACCEL ? " (accelerometer)" : " (gyroscope)");
    }
    SDL_free(ids);
    if (s.device_names.empty())
        std::cout << "[tilt] this device has no accelerometer or gyroscope of its own" << std::endl;
    else
        std::cout << "[tilt] device sensors: " << s.device_names << std::endl;
}

// Quarter turns anticlockwise of the display from the device's natural
// orientation, which is the frame a device's own sensors report in.
int display_quarter_turns(SDL_Window *window) {
    if (window == nullptr) return 0;
    const SDL_DisplayID display = SDL_GetDisplayForWindow(window);
    if (display == 0) return 0;
    const auto turns = [](SDL_DisplayOrientation orientation) {
        switch (orientation) {
        case SDL_ORIENTATION_LANDSCAPE: return 1;          // right side up
        case SDL_ORIENTATION_PORTRAIT_FLIPPED: return 2;
        case SDL_ORIENTATION_LANDSCAPE_FLIPPED: return 3;  // left side up
        default: return 0;
        }
    };
    const SDL_DisplayOrientation current = SDL_GetCurrentDisplayOrientation(display);
    if (current == SDL_ORIENTATION_UNKNOWN) return 0;
    return (turns(current) - turns(SDL_GetNaturalDisplayOrientation(display)) + 4) % 4;
}

// A vector in the device's natural axes, in the screen's.
void to_screen(float v[3], int quarter_turns) {
    const float x = v[0];
    const float y = v[1];
    switch (quarter_turns) {
    case 1: v[0] = -y; v[1] = x; break;
    case 2: v[0] = -x; v[1] = -y; break;
    case 3: v[0] = y; v[1] = -x; break;
    default: break;
    }
}

// The pad's sensors when it has them, else a Steam Deck's read directly,
// else the device's.
bool read_sensors(State &s, SDL_Window *window, tilt::Reading &reading) {
    if (s.pad != nullptr && (s.pad_accel || s.pad_gyro)) {
        if (s.deck) {
            steam_deck_imu::close();
            s.deck = false;
        }
        reading.has_accel = s.pad_accel && SDL_GetGamepadSensorData(s.pad, SDL_SENSOR_ACCEL, reading.accel, 3);
        reading.has_gyro = s.pad_gyro && SDL_GetGamepadSensorData(s.pad, SDL_SENSOR_GYRO, reading.gyro, 3);
        return reading.has_accel || reading.has_gyro;
    }
    s.deck = steam_deck_imu::open();
    if (s.deck) return steam_deck_imu::read(reading);
    open_device_sensors(s);
    if (s.device_accel == nullptr && s.device_gyro == nullptr) return false;
    const int turns = display_quarter_turns(window);
    if (s.device_accel != nullptr) {
        reading.has_accel = SDL_GetSensorData(s.device_accel, reading.accel, 3);
        if (reading.has_accel) to_screen(reading.accel, turns);
    }
    if (s.device_gyro != nullptr) {
        reading.has_gyro = SDL_GetSensorData(s.device_gyro, reading.gyro, 3);
        if (reading.has_gyro) to_screen(reading.gyro, turns);
    }
    return reading.has_accel || reading.has_gyro;
}

tilt::Tuning tuning_now() {
    const settings::Settings &player = settings::current();
    tilt::Tuning tuning;
    tuning.mode = player.tilt_mode;
    tuning.full_tilt = player.tilt_full;
    tuning.dead_zone = player.tilt_dead_zone;
    tuning.invert = player.tilt_invert;
    tuning.level_limit = player.tilt_level_limit;
    return tuning;
}

} // namespace

void gamepad_changed(SDL_Gamepad *pad) {
    State &s = state();
    if (s.pad == pad) return;
    s.pad = pad;
    s.pad_enabled = false;
    s.pad_accel = pad != nullptr && SDL_GamepadHasSensor(pad, SDL_SENSOR_ACCEL);
    s.pad_gyro = pad != nullptr && SDL_GamepadHasSensor(pad, SDL_SENSOR_GYRO);
    s.pad_name = pad != nullptr ? pad_label(pad) : std::string{};
    // Another sensor, another neutral.
    s.estimator.reset();
    s.mapper.recenter();
    if (portablekit::game().tilt == nullptr || pad == nullptr) return;
    if (s.pad_accel || s.pad_gyro) {
        std::cout << "[tilt] " << s.pad_name << ": "
                  << (s.pad_gyro && s.pad_accel ? "gyroscope and accelerometer"
                      : s.pad_gyro              ? "gyroscope only"
                                                : "accelerometer only")
                  << " (" << SDL_GetGamepadSensorDataRate(pad, s.pad_gyro ? SDL_SENSOR_GYRO : SDL_SENSOR_ACCEL)
                  << " Hz)" << std::endl;
    } else {
        std::cout << "[tilt] " << s.pad_name << " has no motion sensors";
        // Steam Input hands the game a virtual pad without them. A Steam
        // Deck's own are read directly; another pad's are not.
        const SDL_GamepadType type = SDL_GetGamepadType(pad);
        if (steam_deck_imu::present())
            std::cout << "; the Steam Deck's own are read directly";
        else if (s.pad_name.find("Steam") != std::string::npos || type == SDL_GAMEPAD_TYPE_XBOX360)
            std::cout << "; under Steam Input, turn Steam Input off for this game to use the pad's own gyroscope, "
                         "or map the gyroscope to a stick in Steam's controller settings";
        std::cout << std::endl;
    }
}

std::uint32_t sample(SDL_Gamepad *pad, SDL_Window *window, bool recenter_button) {
    State &s = state();
    const TiltControls *controls = portablekit::game().tilt;
    const bool on = controls != nullptr && settings::current().tilt;
    if (pad != s.pad) gamepad_changed(pad);
    if (!on) {
        if (s.on) {
            enable_pad_sensors(s, false);
            steam_deck_imu::close();
            s.deck = false;
            s.on = false;
            s.reading = false;
            s.output = {};
        }
        return 0u;
    }
    if (!s.on) {
        s.on = true;
        s.estimator.reset();
        s.mapper.recenter();
        s.last_ns = 0u;
    }
    enable_pad_sensors(s, true);

    if (recenter_button && !s.recenter_down) {
        s.mapper.recenter();
        if (trace()) std::cout << "[tilt] re-centred by the gamepad" << std::endl;
    }
    s.recenter_down = recenter_button;

    const std::uint64_t now = SDL_GetTicksNS();
    const float seconds = s.last_ns == 0u ? 0.0f : static_cast<float>(now - s.last_ns) * 1e-9f;
    s.last_ns = now;
    tilt::Reading reading;
    s.reading = read_sensors(s, window, reading);
    if (!s.reading) {
        s.output = {};
        return 0u;
    }
    s.estimator.update(reading, seconds);
    if (!s.estimator.valid()) return 0u;
    const tilt::Tuning tuning = tuning_now();
    s.output = s.mapper.update(s.estimator.roll(), s.estimator.rate(), seconds, tuning);

    bool down = s.output.direction != 0;
    if (controls->proportional) {
        if (s.output.direction != s.traced_direction || now - s.pulse_ns >= kPulseNs) {
            s.pulse_down = s.pulse.step(s.output.direction, s.output.strength, true);
            s.pulse_ns = now;
        }
        down = s.pulse_down;
    }
    if (trace() && (s.output.direction != s.traced_direction || now - s.traced_ns >= 1'000'000'000u)) {
        std::cout << "[tilt] roll " << std::lround(s.estimator.roll() * 10.0f) / 10.0f << " neutral "
                  << std::lround(s.mapper.neutral() * 10.0f) / 10.0f << " rate " << std::lround(s.estimator.rate())
                  << " deg/s -> "
                  << (s.output.direction < 0 ? "left" : s.output.direction > 0 ? "right" : "none")
                  << " strength " << std::lround(s.output.strength * 100.0f) << "%";
        if (tuning.mode == tilt::Mode::AngleLevel)
            std::cout << " game roll " << std::lround(s.game_roll * 10.0f) / 10.0f << " level "
                      << std::lround(level_degrees() * 10.0f) / 10.0f;
        std::cout << std::endl;
        s.traced_ns = now;
    }
    s.traced_direction = s.output.direction;
    if (!down) return 0u;
    return s.output.direction < 0 ? controls->left : controls->right;
}

void recenter() { state().mapper.recenter(); }

bool gyro_turn(SDL_Gamepad *pad, SDL_Window *window, float &yaw_degrees, float &pitch_degrees) {
    State &s = state();
    yaw_degrees = 0.0f;
    pitch_degrees = 0.0f;
    const settings::Settings &settings_now = settings::current();
    if (pad != s.pad) gamepad_changed(pad);
    if (!settings_now.gyro_camera) {
        if (s.gyro_on && !s.on) enable_pad_sensors(s, false);
        s.gyro_on = false;
        return false;
    }
    if (!s.gyro_on) {
        s.gyro_on = true;
        s.gyro_ns = 0u;
        s.gyro_primed = false;
    }
    enable_pad_sensors(s, true);
    tilt::Reading reading;
    if (!read_sensors(s, window, reading) || !reading.has_gyro) return false;
    const std::uint64_t now = SDL_GetTicksNS();
    const float seconds = s.gyro_ns == 0u ? 0.0f : static_cast<float>(now - s.gyro_ns) * 1e-9f;
    s.gyro_ns = now;
    // A long gap (a pause, the menu) is not a turn.
    if (seconds <= 0.0f || seconds > 0.25f) return false;
    if (reading.has_accel) {
        const float length = std::sqrt(reading.accel[0] * reading.accel[0] + reading.accel[1] * reading.accel[1] +
                                       reading.accel[2] * reading.accel[2]);
        if (length > 1.0f) {
            // Gravity changes slowly; the accelerometer also reads every shake.
            const float k = std::min(1.0f, seconds / 0.2f);
            for (int i = 0; i < 3; ++i) s.up[i] += (reading.accel[i] / length - s.up[i]) * k;
        }
    }
    const float up_length = std::sqrt(s.up[0] * s.up[0] + s.up[1] * s.up[1] + s.up[2] * s.up[2]);
    float up[3] = {0.0f, 1.0f, 0.0f};
    if (up_length > 0.1f)
        for (int i = 0; i < 3; ++i) up[i] = s.up[i] / up_length;
    // Degrees a second about gravity and about the screen's X axis. Turning
    // the device anticlockwise seen from above turns the view left; tipping
    // its top towards the player turns the view up.
    const float about_up = (reading.gyro[0] * up[0] + reading.gyro[1] * up[1] + reading.gyro[2] * up[2]) *
                           kDegreesPerRadian;
    const float about_x = reading.gyro[0] * kDegreesPerRadian;
    // The hand's tremor (8-12 Hz) and the sensor's noise come off with a One
    // Euro filter: a low cutoff while the device moves slowly, for a steady
    // aim, rising with how fast the turn changes, so a deliberate turn is not
    // left behind. Then a still zone that eases in instead of cutting in (no
    // kick when a slow turn crosses it), a response linear past it, and a cap:
    // a flick turns the camera only as far as the device turned, never more.
    const float rates[2] = {about_up, about_x};
    if (!s.gyro_primed) {
        for (int i = 0; i < 2; ++i) {
            s.gyro_rate[i] = rates[i];
            s.gyro_slope[i] = 0.0f;
        }
        s.gyro_primed = true;
    }
    const auto alpha = [&](float cutoff) {
        const float tau = 1.0f / (2.0f * 3.14159265f * cutoff);
        return 1.0f / (1.0f + tau / seconds);
    };
    // Tuned for aiming: a still hand holds the aim, and any deliberate turn
    // comes through at once. A lower cutoff (0.8 Hz before) left the view
    // trailing the hand by a fifth of a second, like a film camera.
    constexpr float kMinCutoff = 3.0f;   // Hz, holding still
    constexpr float kBeta = 0.02f;       // Hz more per degree a second squared
    constexpr float kSlopeCutoff = 1.0f; // Hz, for the rate of change itself
    constexpr float kStill = 1.0f;       // degrees a second: below, nothing
    constexpr float kEase = 4.0f;        // ... eased in up to this
    constexpr float kMaxRate = 720.0f;   // degrees a second at most
    // Gyro sensitivity 100% turns the view as far as the device turned. A
    // game whose camera adds momentum of its own scales it down there.
    constexpr float kGain = 1.0f;
    float smooth[2];
    for (int i = 0; i < 2; ++i) {
        const float slope = (rates[i] - s.gyro_rate[i]) / seconds;
        s.gyro_slope[i] += (slope - s.gyro_slope[i]) * alpha(kSlopeCutoff);
        s.gyro_rate[i] += (rates[i] - s.gyro_rate[i]) * alpha(kMinCutoff + kBeta * std::abs(s.gyro_slope[i]));
        const float magnitude = std::min(std::abs(s.gyro_rate[i]), kMaxRate);
        float out = 0.0f;
        if (magnitude >= kEase) out = magnitude - (kStill + kEase) * 0.5f;
        else if (magnitude > kStill) out = (magnitude - kStill) * (magnitude - kStill) / (2.0f * (kEase - kStill));
        smooth[i] = std::copysign(out, s.gyro_rate[i]);
    }
    // <prefix>_GYRO_RAW=1: the old response (a hard still zone, no filter), to compare.
    static const bool raw = portablekit::env("GYRO_RAW") != nullptr;
    if (raw) {
        constexpr float kOldStill = 1.5f;
        for (int i = 0; i < 2; ++i)
            smooth[i] = std::abs(rates[i]) <= kOldStill ? 0.0f : rates[i] - std::copysign(kOldStill, rates[i]);
    }
    const float speed = settings_now.gyro_camera_speed * (raw ? 1.0f : kGain);
    yaw_degrees = -smooth[0] * seconds * speed * (settings_now.invert_gyro_x ? -1.0f : 1.0f);
    pitch_degrees = -smooth[1] * seconds * speed * (settings_now.invert_gyro_y ? -1.0f : 1.0f);
    return yaw_degrees != 0.0f || pitch_degrees != 0.0f;
}

void set_game_roll(bool valid, float degrees) {
    State &s = state();
    s.game_roll_valid = valid;
    s.game_roll = valid ? degrees : 0.0f;
}

float level_degrees() {
    const State &s = state();
    if (!s.on) return 0.0f;
    if (level_from_device()) return s.reading ? s.output.level_degrees : 0.0f;
    const settings::Settings &player = settings::current();
    if (player.tilt_mode != tilt::Mode::AngleLevel || !s.game_roll_valid) return 0.0f;
    const float limit = std::clamp(player.tilt_level_limit, tilt::kMinLevelLimit, tilt::kMaxLevelLimit);
    return std::clamp(-s.game_roll, -limit, limit);
}

std::string source() {
    State &s = state();
    if (s.pad != nullptr && (s.pad_accel || s.pad_gyro))
        return s.pad_name + (s.pad_gyro && s.pad_accel ? ": gyroscope and accelerometer"
                             : s.pad_gyro              ? ": gyroscope only"
                                                       : ": accelerometer only");
    if (s.deck) return steam_deck_imu::describe();
    if (!s.device_names.empty()) return "This device: " + s.device_names;
    if (s.pad != nullptr) return s.pad_name + " has no motion sensors";
    if (s.device_opened) return "No motion sensors found";
    return "Not read yet";
}

bool reading(float &roll_from_neutral) {
    const State &s = state();
    if (!s.on || !s.reading || !s.estimator.valid()) return false;
    roll_from_neutral = s.estimator.roll() - s.mapper.neutral();
    return true;
}

} // namespace portablekit::input::motion
