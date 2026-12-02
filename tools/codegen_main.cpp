// psp_recomp: the command line of the recompiler (src/codegen.cpp).
#include "psprecomp/codegen.hpp"

#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace {

constexpr const char *kAutoUsage =
    "psp_recomp <ELF> --auto <generated_dir> [load_base_hex] [unit_span_bytes]"
    " [--prefix <symbol_prefix>] [--code START-END ...] [--compact] [--lang c|cpp]";

} // namespace

int main(int argc, char **argv) {
    try {
        if (argc >= 4 && std::string_view(argv[2]) == "--auto") {
            psprecomp::AutoCodegenOptions options;
            std::vector<std::string> positional;
            for (int i = 4; i < argc; ++i) {
                const std::string_view option(argv[i]);
                if (option == "--lang" && i + 1 < argc) {
                    const std::string_view language(argv[++i]);
                    if (language != "c" && language != "cpp") throw psprecomp::Error("--lang takes c or cpp");
                    options.language = language == "c" ? psprecomp::CorpusLanguage::C : psprecomp::CorpusLanguage::Cpp;
                    continue;
                }
                if (option == "--compact") {
                    options.compact = true;
                    continue;
                }
                // A prefixed corpus (an overlay) gets its own symbol names and
                // stays out of the main executable's fast unit table.
                if (option == "--prefix" && i + 1 < argc) {
                    options.symbol_prefix = argv[++i];
                    continue;
                }
                // Code outside the executable sections, as START-END (end
                // exclusive), for an executable whose linker put code in data.
                if (option == "--code" && i + 1 < argc) {
                    const std::string range(argv[++i]);
                    const auto dash = range.find('-');
                    if (dash == std::string::npos) throw psprecomp::Error("--code takes START-END");
                    options.extra_code.push_back(
                        {static_cast<std::uint32_t>(std::stoul(range.substr(0, dash), nullptr, 0)),
                         static_cast<std::uint32_t>(std::stoul(range.substr(dash + 1), nullptr, 0))});
                    continue;
                }
                positional.emplace_back(option);
            }
            if (positional.size() > 2u) {
                std::cerr << "Usage: " << kAutoUsage << "\n";
                return 2;
            }
            if (!positional.empty()) options.load_base = static_cast<std::uint32_t>(std::stoul(positional[0], nullptr, 0));
            if (positional.size() > 1u)
                options.unit_span_bytes = static_cast<std::uint32_t>(std::stoul(positional[1], nullptr, 0));
            (void)psprecomp::generate_auto_corpus(argv[1], argv[3], options);
            return 0;
        }
        if (argc == 4) {
            psprecomp::generate_manual_corpus(argv[1], argv[2], argv[3]);
            return 0;
        }
        std::cerr << "Usage:\n"
                  << "  psp_recomp <ELF> <functions.csv> <generated_manifest.cpp>\n"
                  << "  " << kAutoUsage << "\n";
        return 2;
    } catch (const std::exception &e) {
        std::cerr << "psp_recomp error: " << e.what() << "\n";
        return 1;
    }
}
