#include "frame_interpolation.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <tuple>

namespace portablekit::gpu::interpolation {
namespace {

constexpr float kPi = 3.14159265358979f;

float length3(const float *v) noexcept { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }

// What sprites around a point count for its motion: of any kind within
// kFlowRadius, of its own sheet within kVoteRadius (a list's rows and a word
// or two of each), in pixels of the 480x272 screen; moving alike to within
// kFlowTolerance. The next glyph of a row is within kRowRadius.
constexpr float kFlowRadius = 32.0f;
constexpr float kVoteRadius = 64.0f;
constexpr float kRowRadius = 16.0f;
constexpr float kFlowTolerance = 2.0f;
// Past this many sprites a frame is particles, not an interface, and pairs
// without the flow check; so many sprites around a point tell what moves.
constexpr std::size_t kMaxFlowSprites = 512u;
constexpr std::size_t kMaxFlowNeighbours = 64u;

bool alike(float dx, float dy, float ex, float ey, float tolerance) noexcept {
    return std::abs(dx - ex) <= tolerance && std::abs(dy - ey) <= tolerance;
}
bool still(float dx, float dy) noexcept { return alike(dx, dy, 0.0f, 0.0f, kFlowTolerance); }
float squared(float x, float y) noexcept { return x * x + y * y; }

struct Bucket {
    std::vector<int> older, newer;
};
std::map<std::uint64_t, Bucket> bucket_sprites(const std::vector<Sprite> &older, const std::vector<Sprite> &newer) {
    std::map<std::uint64_t, Bucket> buckets;
    for (int i = 0; i < static_cast<int>(older.size()); ++i) buckets[older[i].key].older.push_back(i);
    for (int i = 0; i < static_cast<int>(newer.size()); ++i) buckets[newer[i].key].newer.push_back(i);
    return buckets;
}

// Pairing without the flow check: a bucket whose sprites all moved alike in
// drawing order keeps it, the rest go nearest to what moved around them.
std::vector<int> match_plain(const std::vector<Sprite> &older, const std::vector<Sprite> &newer, float step) {
    const auto buckets = bucket_sprites(older, newer);
    std::vector<int> mates(older.size(), -1);
    std::map<std::uint32_t, std::vector<int>> anchors;
    for (const auto &[key, bucket] : buckets) {
        const auto &a = bucket.older, &b = bucket.newer;
        if (a.empty() || a.size() != b.size()) continue;
        // A stable run of glyphs can scroll farther than their spacing.
        // Preserve draw order when all instances agree on the translation.
        const float dx = newer[b.front()].x - older[a.front()].x;
        const float dy = newer[b.front()].y - older[a.front()].y;
        bool agree = true;
        for (std::size_t k = 0; k < a.size(); ++k) {
            const float x = newer[b[k]].x - older[a[k]].x, y = newer[b[k]].y - older[a[k]].y;
            agree &= std::abs(x) <= step && std::abs(y) <= step &&
                     std::abs(x - dx) <= 1.0f && std::abs(y - dy) <= 1.0f;
        }
        if (!agree) continue;
        for (std::size_t k = 0; k < a.size(); ++k) {
            mates[a[k]] = b[k];
            anchors[older[a[k]].texture].push_back(a[k]);
        }
    }
    std::vector<bool> taken(newer.size());
    for (const auto &[key, bucket] : buckets) {
        const auto &a = bucket.older, &b = bucket.newer;
        if (a.empty() || b.empty() || mates[a.front()] >= 0) continue;
        // Dense particle batches without a coherent translation retain draw
        // order when counts match. Bound the ambiguous all-pairs search.
        if (a.size() > 4096 / b.size()) {
            if (a.size() == b.size())
                for (std::size_t k = 0; k < a.size(); ++k) mates[a[k]] = b[k];
            continue;
        }
        std::vector<std::tuple<float, float, int, int>> candidates;
        for (const int i : a) {
            float dx = 0, dy = 0, nearest = step * step;
            for (const int anchor : anchors[older[i].texture]) {
                const float distance = squared(older[anchor].x - older[i].x, older[anchor].y - older[i].y);
                if (distance >= nearest) continue;
                nearest = distance;
                dx = newer[mates[anchor]].x - older[anchor].x;
                dy = newer[mates[anchor]].y - older[anchor].y;
            }
            for (const int j : b) {
                const float x = newer[j].x - older[i].x, y = newer[j].y - older[i].y;
                if (!(std::abs(x) <= step && std::abs(y) <= step)) continue;
                candidates.emplace_back(squared(x - dx, y - dy), squared(x, y), i, j);
            }
        }
        std::sort(candidates.begin(), candidates.end());
        for (const auto &[error, distance, i, j] : candidates) {
            if (mates[i] >= 0 || taken[j]) continue;
            mates[i] = j;
            taken[j] = true;
        }
    }
    return mates;
}

} // namespace

std::vector<int> match_sprites(const std::vector<Sprite> &older, const std::vector<Sprite> &newer, float step,
                               bool check_flow, std::vector<char> *trimmed) {
    if (trimmed != nullptr) trimmed->assign(older.size(), 0);
    if (!check_flow || older.size() > kMaxFlowSprites || newer.size() > kMaxFlowSprites)
        return match_plain(older, newer, step);
    const auto buckets = bucket_sprites(older, newer);
    std::vector<std::size_t> bucket_of(older.size());
    std::size_t index = 0;
    for (const auto &[key, bucket] : buckets) {
        for (const int i : bucket.older) bucket_of[static_cast<std::size_t>(i)] = index;
        ++index;
    }
    // Every partner a sprite could have: alike, and within `step`. Drawing
    // order says little: a list draws its highlighted row last, and that row
    // changes as it scrolls.
    struct Candidate {
        int i, j;
        float dx, dy;
        int support;     // sprites of other kinds on its sheet around it that could move alike
        float error;     // from the best supported motion around it
        float distance;
    };
    std::vector<Candidate> candidates;
    std::vector<std::vector<std::size_t>> own(older.size());
    std::vector<int> mates(older.size(), -1);
    std::vector<bool> taken(newer.size());
    for (const auto &[key, bucket] : buckets) {
        const auto &a = bucket.older, &b = bucket.newer;
        if (a.empty() || b.empty()) continue;
        if (a.size() * b.size() > 4096u) {
            // Dense particle batches keep drawing order when counts match.
            if (a.size() == b.size())
                for (std::size_t k = 0; k < a.size(); ++k) {
                    mates[a[k]] = b[k];
                    taken[b[k]] = true;
                }
            continue;
        }
        for (const int i : a)
            for (const int j : b) {
                const float dx = newer[j].x - older[i].x, dy = newer[j].y - older[i].y;
                if (std::abs(dx) > step || std::abs(dy) > step) continue;
                own[i].push_back(candidates.size());
                candidates.push_back({i, j, dx, dy, 0, 0.0f, squared(dx, dy)});
            }
    }
    // A list's scroll is shared by all its glyphs; a glyph that matches one
    // in another row by chance (the same letter in the row leaving and the
    // row coming in, 38 pixels apart) by few.
    std::vector<std::vector<int>> around(older.size());
    for (std::size_t i = 0; i < older.size(); ++i)
        for (std::size_t k = 0; k < older.size() && around[i].size() < kMaxFlowNeighbours; ++k)
            if (k != i && older[k].texture == older[i].texture && bucket_of[k] != bucket_of[i] &&
                squared(older[k].x - older[i].x, older[k].y - older[i].y) <= kVoteRadius * kVoteRadius)
                around[i].push_back(static_cast<int>(k));
    for (Candidate &c : candidates)
        for (const int k : around[static_cast<std::size_t>(c.i)])
            for (const std::size_t other : own[static_cast<std::size_t>(k)])
                if (alike(c.dx, c.dy, candidates[other].dx, candidates[other].dy, kFlowTolerance)) {
                    ++c.support;
                    break;
                }
    // Where sprites around move, a partner that neither moves with them nor
    // is nearly as well supported is a coincidence and is left out; staying
    // put always counts. A row's last glyphs have fewer neighbours, so less
    // support, for the same motion. Partners that move as the sprites around
    // them pair first, the best supported first, then those nearest that
    // motion (a glyph's drop shadow keeps to the shadow).
    std::vector<char> agrees(candidates.size());
    std::vector<std::size_t> accepted;
    for (std::size_t i = 0; i < older.size(); ++i) {
        if (own[i].empty()) continue;
        const Candidate *best = nullptr;
        int moving = 0;
        const auto consider = [&](std::size_t at) {
            const Candidate &c = candidates[at];
            if (best == nullptr || c.support > best->support ||
                (c.support == best->support && c.distance < best->distance))
                best = &c;
            if (!still(c.dx, c.dy)) moving = std::max(moving, c.support);
        };
        for (const std::size_t at : own[i]) consider(at);
        for (const int k : around[i])
            for (const std::size_t at : own[static_cast<std::size_t>(k)]) consider(at);
        const float tolerance = kFlowTolerance + 0.25f * std::max(std::abs(best->dx), std::abs(best->dy));
        const float best_dx = best->dx, best_dy = best->dy;
        for (const std::size_t at : own[i]) {
            Candidate &c = candidates[at];
            c.error = squared(c.dx - best_dx, c.dy - best_dy);
            agrees[at] = alike(c.dx, c.dy, best_dx, best_dy, tolerance) ? 1 : 0;
            if (agrees[at] || still(c.dx, c.dy) || 2 * c.support >= moving) accepted.push_back(at);
        }
    }
    std::sort(accepted.begin(), accepted.end(), [&](std::size_t x, std::size_t y) {
        const Candidate &a = candidates[x], &b = candidates[y];
        if (agrees[x] != agrees[y]) return agrees[x] > agrees[y];
        if (a.support != b.support) return a.support > b.support;
        if (a.error != b.error) return a.error < b.error;
        if (a.distance != b.distance) return a.distance < b.distance;
        return x < y;
    });
    for (const std::size_t at : accepted) {
        const Candidate &c = candidates[at];
        if (mates[static_cast<std::size_t>(c.i)] >= 0 || taken[static_cast<std::size_t>(c.j)]) continue;
        mates[static_cast<std::size_t>(c.i)] = c.j;
        taken[static_cast<std::size_t>(c.j)] = true;
    }
    // Sprites left over of one shape, as many in both frames, in drawing
    // order and within `step`: a panel sliding in past the screen's edge has
    // its hidden part trimmed off its texture coordinates, a new pair each
    // frame, and stood still while the panels beside it slid.
    std::map<std::uint64_t, Bucket> shapes;
    for (std::size_t i = 0; i < older.size(); ++i)
        if (mates[i] < 0 && older[i].shape != 0u) shapes[older[i].shape].older.push_back(static_cast<int>(i));
    for (std::size_t j = 0; j < newer.size(); ++j)
        if (!taken[j] && newer[j].shape != 0u) shapes[newer[j].shape].newer.push_back(static_cast<int>(j));
    // A trim keeps one side or one corner; a scroll (a map panned by its
    // texture coordinates) keeps the extent and moves less than half of it.
    // A glyph or a flipbook's next cell moves a whole cell.
    const auto trim = [](const Sprite &a, const Sprite &b) {
        const bool u_same = a.u0 == b.u0 && a.u1 == b.u1, v_same = a.v0 == b.v0 && a.v1 == b.v1;
        const bool u_side = (a.u0 == b.u0) != (a.u1 == b.u1), v_side = (a.v0 == b.v0) != (a.v1 == b.v1);
        if ((u_same && v_side) || (v_same && u_side) || (u_side && v_side)) return true;
        const float width = a.u1 - a.u0, height = a.v1 - a.v0;
        return !(u_same && v_same) && std::abs(b.u1 - b.u0 - width) < 0.5f && std::abs(b.v1 - b.v0 - height) < 0.5f &&
               2.0f * std::abs(b.u0 - a.u0) < width + (b.u0 == a.u0 ? 1.0f : 0.0f) &&
               2.0f * std::abs(b.v0 - a.v0) < height + (b.v0 == a.v0 ? 1.0f : 0.0f);
    };
    for (const auto &[shape, bucket] : shapes) {
        const auto &a = bucket.older, &b = bucket.newer;
        if (a.empty() || a.size() != b.size()) continue;
        for (std::size_t k = 0; k < a.size(); ++k) {
            const Sprite &from = older[a[k]], &to = newer[b[k]];
            if (std::abs(to.x - from.x) > step || std::abs(to.y - from.y) > step || !trim(from, to)) continue;
            mates[a[k]] = b[k];
            if (trimmed != nullptr) (*trimmed)[a[k]] = 1;
        }
    }
    return mates;
}

void sprite_flows(const std::vector<Sprite> &older, const std::vector<Sprite> &newer, const std::vector<int> &mates,
                  std::vector<SpriteFlow> &older_flows, std::vector<SpriteFlow> &newer_flows) {
    older_flows.assign(older.size(), SpriteFlow{});
    newer_flows.assign(newer.size(), SpriteFlow{});
    if (older.size() > kMaxFlowSprites || newer.size() > kMaxFlowSprites) return;
    // The pairs, where the older and where the newer frame have them.
    struct Move {
        float x, y, dx, dy;
        std::uint32_t texture;
        int older, newer;
    };
    std::vector<Move> from, to;
    std::vector<char> leaving(older.size(), 1), coming(newer.size(), 1);
    for (int i = 0; i < static_cast<int>(older.size()); ++i) {
        const int j = mates[static_cast<std::size_t>(i)];
        if (j < 0) continue;
        leaving[static_cast<std::size_t>(i)] = coming[static_cast<std::size_t>(j)] = 0;
        const Sprite &a = older[static_cast<std::size_t>(i)], &b = newer[static_cast<std::size_t>(j)];
        from.push_back({a.x, a.y, b.x - a.x, b.y - a.y, a.texture, i, j});
        to.push_back({b.x, b.y, b.x - a.x, b.y - a.y, b.texture, i, j});
    }
    // The motion most pairs around a sprite share: of its own sheet first,
    // since static text of another (a footer under a list) must not hold
    // the list's rows, then of any. True when that decided it, moving or not.
    const auto place = [&](const Sprite &sprite, const std::vector<Move> &moves, SpriteFlow &flow) {
        for (const bool own_sheet : {true, false}) {
            const float radius = own_sheet ? kVoteRadius : kFlowRadius;
            std::vector<const Move *> near;
            for (const Move &move : moves)
                if ((!own_sheet || move.texture == sprite.texture) && near.size() < kMaxFlowNeighbours &&
                    squared(move.x - sprite.x, move.y - sprite.y) <= radius * radius)
                    near.push_back(&move);
            const Move *best = nullptr;
            int support = 0;
            for (const Move *a : near) {
                int count = 0;
                for (const Move *b : near) count += alike(a->dx, a->dy, b->dx, b->dy, kFlowTolerance) ? 1 : 0;
                if (count > support) {
                    best = a;
                    support = count;
                }
            }
            if (support < 2) continue;
            if (still(best->dx, best->dy)) return true;
            // Kept inside the bounds of what moves with it, in both frames:
            // the list's rows around it, where they were and where they went.
            flow = {best->dx, best->dy, sprite.left, sprite.top, sprite.right, sprite.bottom, true, true};
            for (const Move *move : near) {
                if (!alike(move->dx, move->dy, best->dx, best->dy, kFlowTolerance)) continue;
                for (const Sprite *s : {&older[static_cast<std::size_t>(move->older)],
                                        &newer[static_cast<std::size_t>(move->newer)]}) {
                    flow.left = std::min(flow.left, s->left);
                    flow.top = std::min(flow.top, s->top);
                    flow.right = std::max(flow.right, s->right);
                    flow.bottom = std::max(flow.bottom, s->bottom);
                }
            }
            return true;
        }
        return false;
    };
    // A row's glyphs nothing decided go as the glyph beside them does: a
    // long name leaving the list past the rows that move around it.
    const auto spread = [](const std::vector<Sprite> &sprites, const std::vector<char> &alone,
                           std::vector<char> &decided, std::vector<SpriteFlow> &flows) {
        for (bool changed = true; changed;) {
            changed = false;
            for (std::size_t u = 0; u < sprites.size(); ++u) {
                if (!alone[u] || decided[u]) continue;
                for (std::size_t v = 0; v < sprites.size(); ++v) {
                    if (!alone[v] || !flows[v].moving || sprites[v].texture != sprites[u].texture ||
                        squared(sprites[v].x - sprites[u].x, sprites[v].y - sprites[u].y) > kRowRadius * kRowRadius)
                        continue;
                    SpriteFlow flow = flows[v];
                    flow.left = std::min(flow.left, sprites[u].left);
                    flow.top = std::min(flow.top, sprites[u].top);
                    flow.right = std::max(flow.right, sprites[u].right);
                    flow.bottom = std::max(flow.bottom, sprites[u].bottom);
                    flows[u] = flow;
                    decided[u] = 1;
                    changed = true;
                    break;
                }
            }
        }
    };
    std::vector<char> older_decided(older.size()), newer_decided(newer.size());
    for (std::size_t i = 0; i < older.size(); ++i)
        if (leaving[i]) older_decided[i] = place(older[i], from, older_flows[i]) ? 1 : 0;
    for (std::size_t j = 0; j < newer.size(); ++j)
        if (coming[j]) newer_decided[j] = place(newer[j], to, newer_flows[j]) ? 1 : 0;
    spread(older, leaving, older_decided, older_flows);
    spread(newer, coming, newer_decided, newer_flows);
    const auto area = [](float left, float top, float right, float bottom) {
        return std::max(0.0f, right - left) * std::max(0.0f, bottom - top);
    };
    for (std::size_t i = 0; i < older.size(); ++i) {
        SpriteFlow &out = older_flows[i];
        if (!out.moving) continue;
        const Sprite &a = older[i];
        const float left = a.left + out.dx, top = a.top + out.dy, right = a.right + out.dx, bottom = a.bottom + out.dy;
        for (std::size_t j = 0; j < newer.size(); ++j) {
            SpriteFlow &in = newer_flows[j];
            const Sprite &b = newer[j];
            if (!in.moving) continue;
            const float common = area(std::max(left, b.left), std::max(top, b.top), std::min(right, b.right),
                                      std::min(bottom, b.bottom));
            if (common <= 0.0f ||
                2.0f * common < std::min(area(left, top, right, bottom), area(b.left, b.top, b.right, b.bottom)))
                continue;
            out.clip = false;
            in.moving = false;
            break;
        }
    }
}

DrawSummary summarize(const DrawCall &call) {
    DrawSummary draw{};
    draw.vertex_address = call.vertex_address;
    draw.index_address = call.index_address;
    draw.vertex_type = call.vertex_type;
    draw.texture_address = call.texture.enabled ? call.texture.address : 0u;
    draw.count = call.primitive_count;
    draw.primitive = call.primitive;
    draw.target = call.target.color_address;
    draw.perspective = !call.through && !call.clear_mode && !is_orthographic(call.projection);
    draw.transformed = !call.through && !call.clear_mode;
    // Vertex type bits 9..10 give the weight format; ge_state.cpp's
    // decode_vertices skins exactly the transformed vertices that have one.
    draw.skinned = ((call.vertex_type >> 9u) & 3u) != 0u && !call.through;
    draw.through = call.through && !call.clear_mode;
    draw.world = call.world;
    draw.view = call.view;
    draw.projection = call.projection;
    draw.key_hash = Matcher::hash_of(draw);
    draw.eye_translation = Matcher::eye_translation_of(draw);
    draw.prepared = true;
    return draw;
}

void mark_eligible(std::vector<DrawSummary> &draws, std::uint32_t displayed, bool orthographic) noexcept {
    for (DrawSummary &draw : draws)
        draw.eligible = (draw.perspective || (orthographic && draw.transformed)) && draw.target == displayed;
}

bool is_orthographic(const Matrix &projection) noexcept {
    // A perspective projection copies -z into w: row 3 is (0, 0, -1, 0).
    return std::fabs(projection[11]) < 1e-6f;
}

std::size_t Matcher::KeyHash::operator()(const Key &key) const noexcept {
    std::uint64_t hash = 1469598103934665603ull;
    const auto mix = [&](std::uint32_t value) {
        hash ^= value;
        hash *= 1099511628211ull;
    };
    mix(key.vertex_address);
    mix(key.index_address);
    mix(key.vertex_type);
    mix(key.texture_address);
    mix(key.count);
    mix(key.primitive);
    return static_cast<std::size_t>(hash);
}

std::uint64_t Matcher::hash_of(const DrawSummary &draw) noexcept { return KeyHash{}(key_of(draw)); }

std::array<float, 3> Matcher::eye_translation_of(const DrawSummary &draw) noexcept {
    // Column 3 of multiply(view, world), term for term as multiply() sums it.
    std::array<float, 3> column{};
    for (std::uint32_t row = 0; row < 3u; ++row) {
        float sum = 0.0f;
        for (std::uint32_t k = 0; k < 4u; ++k) sum += draw.view[k * 4u + row] * draw.world[12u + k];
        column[row] = sum;
    }
    return column;
}

Matcher::Key Matcher::key_of(const DrawSummary &draw) noexcept {
    return Key{draw.vertex_address, draw.index_address, draw.vertex_type, draw.texture_address, draw.count,
               static_cast<std::uint8_t>(draw.primitive)};
}

const Matching &Matcher::match(const std::vector<DrawSummary> &older, const std::vector<DrawSummary> &newer,
                               const CutThresholds &thresholds) {
    Matching &out = result_;
    // The vector keeps its capacity from one frame to the next.
    std::vector<std::int32_t> newer_of = std::move(out.newer_of);
    out = Matching{};
    out.newer_of = std::move(newer_of);
    out.newer_of.assign(older.size(), -1);

    // The newer frame's eligible draws by key, in an open-addressed table
    // rebuilt each frame: each key's draws are chained in drawing order, and
    // the chain's cursor hands them to the older frame's draws of that key
    // one after another.
    std::size_t eligible = 0u;
    for (const DrawSummary &draw : newer) eligible += draw.eligible ? 1u : 0u;
    std::size_t capacity = 64u;
    while (capacity < eligible * 2u) capacity *= 2u;
    slots_.assign(capacity, Slot{});
    next_.assign(newer.size(), -1);
    const std::size_t mask = capacity - 1u;
    const auto slot_for = [&](const Key &key, const DrawSummary &draw) -> Slot & {
        std::size_t at = static_cast<std::size_t>(draw.prepared ? draw.key_hash : KeyHash{}(key)) & mask;
        while (slots_[at].first >= 0 && !(slots_[at].key == key)) at = (at + 1u) & mask;
        return slots_[at];
    };
    for (std::size_t i = 0; i < newer.size(); ++i) {
        if (!newer[i].eligible) continue;
        ++out.eligible_newer;
        const Key key = key_of(newer[i]);
        Slot &slot = slot_for(key, newer[i]);
        const auto index = static_cast<std::int32_t>(i);
        if (slot.first < 0) {
            slot.key = key;
            slot.first = slot.cursor = index;
        } else {
            next_[static_cast<std::size_t>(slot.last)] = index;
        }
        slot.last = index;
    }
    shared_.assign(older.size(), 0u);
    for (std::size_t i = 0; i < older.size(); ++i) {
        if (!older[i].eligible) continue;
        ++out.eligible_older;
        Slot &slot = slot_for(key_of(older[i]), older[i]);
        if (slot.first < 0 || slot.cursor < 0) continue;
        out.newer_of[i] = slot.cursor;
        shared_[i] = slot.first != slot.last ? 1u : 0u;
        slot.cursor = next_[static_cast<std::size_t>(slot.cursor)];
        ++out.matched;
    }

    // How the camera moved: this game keeps the view matrix almost fixed and
    // puts the camera's rotation into every world matrix, so the camera shows
    // in how each matched draw moved in eye space (view times world). Most of
    // a scene stands still, so the median over the matched draws is the
    // camera's turn and move, and characters moving on their own do not
    // count. A sample of up to 256 pairs spread over the frame is enough.
    struct Sample {
        float turn;
        Matrix motion;
    };
    std::vector<Sample> samples;
    const std::size_t stride = std::max<std::size_t>(1u, out.matched / 256u);
    std::size_t seen = 0u;
    for (std::size_t i = 0; i < older.size(); ++i) {
        const std::int32_t partner = out.newer_of[i];
        if (partner < 0 || seen++ % stride != 0u) continue;
        const DrawSummary &from = older[i];
        const DrawSummary &to = newer[static_cast<std::size_t>(partner)];
        Matrix before_inverse{};
        if (!affine_inverse(multiply(from.view, from.world), before_inverse)) continue;
        const Matrix motion = multiply(multiply(to.view, to.world), before_inverse);
        Matrix identity{};
        identity[0] = identity[5] = identity[10] = identity[15] = 1.0f;
        samples.push_back({rotation_angle_degrees(identity, motion), motion});
    }
    if (!samples.empty()) {
        const auto middle = samples.begin() + static_cast<std::ptrdiff_t>(samples.size() / 2u);
        std::nth_element(samples.begin(), middle, samples.end(),
                         [](const Sample &a, const Sample &b) { return a.turn < b.turn; });
        out.camera_found = true;
        out.camera_angle_degrees = middle->turn;
        out.camera = middle->motion;
        out.camera_distance = std::sqrt(out.camera[12] * out.camera[12] + out.camera[13] * out.camera[13] +
                                        out.camera[14] * out.camera[14]);
        // Scenery that stands still moves exactly as the camera did, so the
        // share of the sample that did says how much of one scene the pairs
        // are, whatever else the frames draw.
        std::size_t agreeing = 0u;
        for (const Sample &sample : samples) {
            const float dx = sample.motion[12] - out.camera[12];
            const float dy = sample.motion[13] - out.camera[13];
            const float dz = sample.motion[14] - out.camera[14];
            if (rotation_angle_degrees(out.camera, sample.motion) <= thresholds.agreeing_angle_degrees &&
                dx * dx + dy * dy + dz * dz <= thresholds.agreeing_distance * thresholds.agreeing_distance)
                ++agreeing;
        }
        out.agreeing_fraction = static_cast<float>(agreeing) / static_cast<float>(samples.size());
    }

    // Instances of one mesh were paired in drawing order, which the game
    // changes when it reorders its actors, and which pairs the wrong ones
    // when one leaves the view as another comes in: guards at the edge of
    // the screen blended into each other, or were drawn twice. With the
    // camera's motion known, each key's instances are paired closest first,
    // by how far each newer one is from where that motion puts each older
    // one; a pair further apart than max_own_motion is not made, so what
    // left and what came in are each handled alone.
    if (out.camera_found && thresholds.nearest_instances) {
        const Matrix &c = out.camera;
        const float limit = thresholds.max_own_motion * thresholds.max_own_motion;
        instances_.clear();
        for (std::size_t i = 0; i < older.size(); ++i) {
            if (!older[i].eligible) continue;
            const Slot &slot = slot_for(key_of(older[i]), older[i]);
            if (slot.first < 0) continue;
            instances_.emplace_back(static_cast<std::size_t>(&slot - slots_.data()), static_cast<std::int32_t>(i));
        }
        std::sort(instances_.begin(), instances_.end());
        taken_.assign(newer.size(), 0u);
        for (std::size_t run = 0; run < instances_.size();) {
            const std::size_t slot = instances_[run].first;
            std::size_t end = run;
            while (end < instances_.size() && instances_[end].first == slot) ++end;
            const Slot &chain = slots_[slot];
            const std::size_t olders = end - run;
            std::size_t newers = 0u;
            for (std::int32_t n = chain.first; n >= 0; n = next_[static_cast<std::size_t>(n)]) ++newers;
            // Unique meshes keep their pair; a mesh drawn hundreds of times
            // (grass, say) keeps drawing order rather than cost a frame.
            if ((olders == 1u && newers == 1u) || olders * newers > 16384u) {
                run = end;
                continue;
            }
            candidates_.clear();
            for (std::size_t k = run; k < end; ++k) {
                const DrawSummary &from = older[static_cast<std::size_t>(instances_[k].second)];
                const std::array<float, 3> before = from.prepared ? from.eye_translation : eye_translation_of(from);
                std::array<float, 3> predicted{};
                for (std::size_t row = 0; row < 3u; ++row)
                    predicted[row] =
                        c[row] * before[0] + c[4u + row] * before[1] + c[8u + row] * before[2] + c[12u + row];
                for (std::int32_t n = chain.first; n >= 0; n = next_[static_cast<std::size_t>(n)]) {
                    const DrawSummary &to = newer[static_cast<std::size_t>(n)];
                    const std::array<float, 3> after = to.prepared ? to.eye_translation : eye_translation_of(to);
                    float distance = 0.0f;
                    for (std::size_t row = 0; row < 3u; ++row)
                        distance += (after[row] - predicted[row]) * (after[row] - predicted[row]);
                    if (limit > 0.0f && distance > limit) continue;
                    candidates_.push_back({distance, static_cast<std::int32_t>(k), n});
                }
            }
            std::sort(candidates_.begin(), candidates_.end(),
                      [](const Candidate &a, const Candidate &b) { return a.distance < b.distance; });
            for (std::size_t k = run; k < end; ++k) {
                std::int32_t &partner = out.newer_of[static_cast<std::size_t>(instances_[k].second)];
                if (partner >= 0) --out.matched;
                partner = -1;
            }
            for (const Candidate &pair : candidates_) {
                std::int32_t &partner =
                    out.newer_of[static_cast<std::size_t>(instances_[static_cast<std::size_t>(pair.older)].second)];
                if (partner >= 0 || taken_[static_cast<std::size_t>(pair.newer)] != 0u) continue;
                partner = pair.newer;
                taken_[static_cast<std::size_t>(pair.newer)] = 1u;
                ++out.matched;
            }
            run = end;
        }
    }

    // Each pair's own motion: where the camera's motion would have taken the
    // older draw against where the newer one is, in eye space.
    if (out.camera_found && thresholds.max_own_motion > 0.0f) {
        const Matrix &c = out.camera;
        // Only the translation column of view times world is used; summarize()
        // stores it (eye_translation_of, the same sums as multiply()).
        for (std::size_t i = 0; i < older.size(); ++i) {
            const std::int32_t partner = out.newer_of[i];
            if (partner < 0) continue;
            const DrawSummary &from = older[i];
            const DrawSummary &to = newer[static_cast<std::size_t>(partner)];
            const std::array<float, 3> before_column = from.prepared ? from.eye_translation : eye_translation_of(from);
            const std::array<float, 3> after_column = to.prepared ? to.eye_translation : eye_translation_of(to);
            float distance = 0.0f;
            for (std::size_t row = 0; row < 3u; ++row) {
                const float predicted = c[row] * before_column[0] + c[4u + row] * before_column[1] +
                                        c[8u + row] * before_column[2] + c[12u + row];
                const float d = after_column[row] - predicted;
                distance += d * d;
            }
            distance = std::sqrt(distance);
            if (distance > thresholds.max_own_motion) {
                out.newer_of[i] = Matching::kFollowCamera;
                ++out.rejected;
                out.max_rejected_motion = std::max(out.max_rejected_motion, distance);
                if (shared_[i] != 0u) ++out.rejected_shared;
            } else {
                out.max_own_motion = std::max(out.max_own_motion, distance);
            }
        }
    }

    float max_angle = thresholds.max_camera_angle_degrees;
    float max_distance = thresholds.max_camera_distance;
    if (previous_blended_) {
        max_angle = std::clamp(previous_angle_degrees_ * thresholds.continuous_growth +
                                   thresholds.continuous_angle_margin_degrees,
                               max_angle, std::max(max_angle, thresholds.max_continuous_angle_degrees));
        max_distance = std::clamp(previous_distance_ * thresholds.continuous_growth +
                                      thresholds.continuous_distance_margin,
                                  max_distance, std::max(max_distance, thresholds.max_continuous_distance));
    }
    if (thresholds.through && thresholds.through_alone && out.eligible_newer == 0u && out.eligible_older == 0u) {
        // Nothing in 3D in either frame: a menu, blended by its sprites alone.
    } else if (out.eligible_newer == 0u || out.matched == 0u) {
        out.cut = "nothing to blend";
    } else if (const float smaller = static_cast<float>(std::min(out.eligible_newer, out.eligible_older));
               static_cast<float>(out.matched) < thresholds.min_matched_fraction * smaller &&
               (static_cast<float>(out.matched) < thresholds.min_agreeing_matched_fraction * smaller ||
                out.agreeing_fraction < thresholds.min_agreeing_fraction)) {
        // Against the smaller frame: a turn that brings a block of scenery
        // into view (or takes one out) doubles one side's draws in a single
        // frame, while a new scene matches little of either. Effects drawn
        // from new vertices every frame (hundreds of smoke quads) match
        // nothing either, so fewer pairs are enough when they moved together.
        out.cut = "few draws match";
    } else if (out.camera_found && out.camera_angle_degrees > max_angle) {
        out.cut = "camera turned";
    } else if (out.camera_found && out.camera_distance > max_distance) {
        out.cut = "camera moved";
    }
    out.continued = out.cut == nullptr && out.camera_found &&
                    (out.camera_angle_degrees > thresholds.max_camera_angle_degrees ||
                     out.camera_distance > thresholds.max_camera_distance);
    previous_blended_ = out.cut == nullptr;
    previous_angle_degrees_ = out.camera_found ? out.camera_angle_degrees : 0.0f;
    previous_distance_ = out.camera_found ? out.camera_distance : 0.0f;
    return out;
}

Matrix blend_affine(const Matrix &a, const Matrix &b, float t) noexcept {
    Matrix out = blend_linear(a, b, t);
    for (std::uint32_t column = 0; column < 3u; ++column) {
        float *axis = out.data() + column * 4u;
        const float length = length3(axis);
        if (length < 1e-12f) continue;
        const float wanted = length3(a.data() + column * 4u) * (1.0f - t) + length3(b.data() + column * 4u) * t;
        const float scale = wanted / length;
        for (std::uint32_t row = 0; row < 3u; ++row) axis[row] *= scale;
    }
    return out;
}

Matrix multiply(const Matrix &a, const Matrix &b) noexcept {
    Matrix out{};
    for (std::uint32_t column = 0; column < 4u; ++column) {
        for (std::uint32_t row = 0; row < 4u; ++row) {
            float sum = 0.0f;
            for (std::uint32_t k = 0; k < 4u; ++k) sum += a[k * 4u + row] * b[column * 4u + k];
            out[column * 4u + row] = sum;
        }
    }
    return out;
}

Matrix blend_linear(const Matrix &a, const Matrix &b, float t) noexcept {
    Matrix out{};
    for (std::size_t i = 0; i < out.size(); ++i) out[i] = a[i] + (b[i] - a[i]) * t;
    return out;
}

float rotation_angle_degrees(const Matrix &a, const Matrix &b) noexcept {
    // trace(Ra^T Rb) = 1 + 2 cos(angle) for two rotations; the columns are
    // normalised first so a uniform scale does not read as a turn.
    float trace = 0.0f;
    for (std::uint32_t column = 0; column < 3u; ++column) {
        const float *x = a.data() + column * 4u;
        const float *y = b.data() + column * 4u;
        const float lengths = length3(x) * length3(y);
        if (lengths < 1e-12f) return 180.0f;
        trace += (x[0] * y[0] + x[1] * y[1] + x[2] * y[2]) / lengths;
    }
    const float cosine = std::clamp((trace - 1.0f) * 0.5f, -1.0f, 1.0f);
    return std::acos(cosine) * 180.0f / kPi;
}

float blend_offset(float from, float to, float t, float max_scroll) noexcept {
    return scrolls(from, to, max_scroll) ? from + (to - from) * t : from;
}

bool affine_inverse(const Matrix &m, Matrix &out) noexcept {
    // The 3x3 part by its adjugate; column-major, element (row, column) at
    // column * 4 + row.
    const auto at = [&](int row, int column) { return m[static_cast<std::size_t>(column * 4 + row)]; };
    const float c00 = at(1, 1) * at(2, 2) - at(1, 2) * at(2, 1);
    const float c01 = at(1, 2) * at(2, 0) - at(1, 0) * at(2, 2);
    const float c02 = at(1, 0) * at(2, 1) - at(1, 1) * at(2, 0);
    const float determinant = at(0, 0) * c00 + at(0, 1) * c01 + at(0, 2) * c02;
    if (!(std::fabs(determinant) > 1e-12f)) return false;
    const float f = 1.0f / determinant;
    Matrix r{};
    const auto set = [&](int row, int column, float value) { r[static_cast<std::size_t>(column * 4 + row)] = value; };
    set(0, 0, c00 * f);
    set(1, 0, c01 * f);
    set(2, 0, c02 * f);
    set(0, 1, (at(0, 2) * at(2, 1) - at(0, 1) * at(2, 2)) * f);
    set(1, 1, (at(0, 0) * at(2, 2) - at(0, 2) * at(2, 0)) * f);
    set(2, 1, (at(0, 1) * at(2, 0) - at(0, 0) * at(2, 1)) * f);
    set(0, 2, (at(0, 1) * at(1, 2) - at(0, 2) * at(1, 1)) * f);
    set(1, 2, (at(0, 2) * at(1, 0) - at(0, 0) * at(1, 2)) * f);
    set(2, 2, (at(0, 0) * at(1, 1) - at(0, 1) * at(1, 0)) * f);
    for (int row = 0; row < 3; ++row) {
        float sum = 0.0f;
        for (int k = 0; k < 3; ++k) sum += r[static_cast<std::size_t>(k * 4 + row)] * m[static_cast<std::size_t>(12 + k)];
        set(row, 3, -sum);
    }
    r[15] = 1.0f;
    out = r;
    return true;
}

namespace {

using Vec3 = std::array<float, 3>;

Vec3 cross(const Vec3 &a, const Vec3 &b) noexcept {
    return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
}
float dot(const Vec3 &a, const Vec3 &b) noexcept { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }

// The rotation by `angle` radians about the unit `axis`, as a 3x3 inside a
// column-major 4x4.
void put_rotation(Matrix &m, const Vec3 &u, float angle) noexcept {
    const float c = std::cos(angle), s = std::sin(angle), k = 1.0f - c;
    m[0] = c + u[0] * u[0] * k;
    m[1] = u[1] * u[0] * k + u[2] * s;
    m[2] = u[2] * u[0] * k - u[1] * s;
    m[4] = u[0] * u[1] * k - u[2] * s;
    m[5] = c + u[1] * u[1] * k;
    m[6] = u[2] * u[1] * k + u[0] * s;
    m[8] = u[0] * u[2] * k + u[1] * s;
    m[9] = u[1] * u[2] * k - u[0] * s;
    m[10] = c + u[2] * u[2] * k;
}

} // namespace

RigidMotion rigid_motion(const Matrix &m) noexcept {
    RigidMotion motion{};
    if (!affine_inverse(m, motion.inverse)) return motion;
    // The nearest rotation's quaternion, from the columns normalised.
    std::array<Vec3, 3> column{};
    for (std::size_t c = 0; c < 3u; ++c) {
        const float length = length3(m.data() + c * 4u);
        if (length < 1e-12f) return motion;
        for (std::size_t r = 0; r < 3u; ++r) column[c][r] = m[c * 4u + r] / length;
    }
    const float trace = column[0][0] + column[1][1] + column[2][2];
    float w = 0.0f, x = 0.0f, y = 0.0f, z = 0.0f;
    if (trace > 0.0f) {
        const float s = std::sqrt(trace + 1.0f) * 2.0f;
        w = 0.25f * s;
        x = (column[1][2] - column[2][1]) / s;
        y = (column[2][0] - column[0][2]) / s;
        z = (column[0][1] - column[1][0]) / s;
    } else if (column[0][0] > column[1][1] && column[0][0] > column[2][2]) {
        const float s = std::sqrt(1.0f + column[0][0] - column[1][1] - column[2][2]) * 2.0f;
        w = (column[1][2] - column[2][1]) / s;
        x = 0.25f * s;
        y = (column[1][0] + column[0][1]) / s;
        z = (column[2][0] + column[0][2]) / s;
    } else if (column[1][1] > column[2][2]) {
        const float s = std::sqrt(1.0f + column[1][1] - column[0][0] - column[2][2]) * 2.0f;
        w = (column[2][0] - column[0][2]) / s;
        x = (column[1][0] + column[0][1]) / s;
        y = 0.25f * s;
        z = (column[2][1] + column[1][2]) / s;
    } else {
        const float s = std::sqrt(1.0f + column[2][2] - column[0][0] - column[1][1]) * 2.0f;
        w = (column[0][1] - column[1][0]) / s;
        x = (column[2][0] + column[0][2]) / s;
        y = (column[2][1] + column[1][2]) / s;
        z = 0.25f * s;
    }
    if (w < 0.0f) {
        w = -w;
        x = -x;
        y = -y;
        z = -z;
    }
    const float sine = std::sqrt(x * x + y * y + z * z);
    motion.translation = {m[12], m[13], m[14]};
    motion.angle = 2.0f * std::atan2(sine, w);
    motion.valid = true;
    if (sine < 1e-6f) {
        motion.angle = 0.0f;
        motion.slide = motion.translation;
        return motion;
    }
    motion.axis = {x / sine, y / sine, z / sine};
    const Vec3 &u = motion.axis;
    const Vec3 &p = motion.translation;
    const float along = dot(p, u);
    motion.slide = {u[0] * along, u[1] * along, u[2] * along};
    const Vec3 across{p[0] - motion.slide[0], p[1] - motion.slide[1], p[2] - motion.slide[2]};
    // The point the turn leaves in place: (I - R) c = across, with c on the
    // plane through the origin across the axis.
    const float cotangent = 1.0f / std::tan(0.5f * motion.angle);
    const Vec3 side = cross(u, across);
    motion.centre = {0.5f * (across[0] + cotangent * side[0]), 0.5f * (across[1] + cotangent * side[1]),
                     0.5f * (across[2] + cotangent * side[2])};
    return motion;
}

Matrix rigid_at(const RigidMotion &motion, float t) noexcept {
    Matrix out{};
    out[0] = out[5] = out[10] = out[15] = 1.0f;
    if (!motion.valid) return out;
    put_rotation(out, motion.axis, motion.angle * t);
    // x -> R_t (x - c) + c + t * slide
    const Vec3 &c = motion.centre;
    for (std::size_t row = 0; row < 3u; ++row) {
        const float turned = out[row] * c[0] + out[4u + row] * c[1] + out[8u + row] * c[2];
        out[12u + row] = c[row] - turned + t * motion.slide[row];
    }
    return out;
}

Matrix blend_eye(const Matrix &older, const Matrix &newer, const RigidMotion &camera, float t) noexcept {
    if (older == newer) return older;
    if (!camera.valid) return blend_affine(older, newer, t);
    // The newer transform as the older camera would have seen it, then the
    // camera's own motion a fraction of the way.
    const Matrix own = multiply(camera.inverse, newer);
    return multiply(rigid_at(camera, t), blend_affine(older, own, t));
}

} // namespace portablekit::gpu::interpolation
