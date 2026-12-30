// The made-up game of tests/embed_corpus_test.py. The executable it accepts
// comes from the environment, so one program can be given two of them.
#include "profile.hpp"

#include <cstdlib>

namespace portablekit {

const GameProfile &game() {
    static const char *accepted = std::getenv("EMBED_TEST_SHA256");
    static const GameProfile profile{
        .app_name = "EmbedCorpusGame",
        .project_name = "PortableKit",
        .env_prefix = "EMBEDTEST",
        .data_organization = "PortableKit",
        .data_application = "embed-corpus-test",
        .disc_id = "TEST00002",
        .disc_id_display = "TEST-00002",
        .game_title = "Embedded corpus test",
        .executable_path_on_disc = "PSP_GAME/SYSDIR/EBOOT.BIN",
        .param_sfo_path_on_disc = "PSP_GAME/PARAM.SFO",
        .encrypted_executable_sha256 = "",
        .executable_sha256 = accepted != nullptr ? accepted : "",
        .decryption_tag = 0u,
        .decryption_key = {},
        .load_base = 0x08804000u,
        .guest_ram_bytes = 32u * 1024u * 1024u,
        .boot_path = "disc0:/PSP_GAME/SYSDIR/EBOOT.BIN",
        .overlay_slots = {},
        .save_game_name = "TEST00002",
        .save_folders = {},
        .adhoc_product_code = "TEST00002",
    };
    return profile;
}

} // namespace portablekit
