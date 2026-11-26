module;

#include <string>
#include <vector>
#include <unordered_map>
#include <cstdint>

module carton;

uint64_t hash_depfiles(std::unordered_map<std::string, uint64_t> &hash_history, const fs::path &depfile);

std::unordered_map<std::string, Fingerprint> &
fingerprint_of(std::unordered_map<std::string, std::unordered_map<std::string, Fingerprint>> &self, const std::string &build_dir);

void CompileCommand::compile_multi(
    std::unordered_map<std::string, std::unordered_map<std::string, Fingerprint>> &fingerprint_map,
    std::unordered_map<std::string, uint64_t>                                     &hash_history,
    const std::vector<CompileCommand>                                             &commands
) {
    std::vector<size_t> indices;
    for (size_t i = 0; i < commands.size(); ++i) {
        auto &cc = commands[i];
        if (!cc.is_done)
            indices.push_back(i);
    }

    if (indices.empty())
        return;

    std::string current_title;
    for (size_t i = 0; i < indices.size(); ++i) {
        auto &cc = commands[indices[i]];

        if (current_title != cc.title) {
            if (!current_title.empty())
                print_end_progress();

            current_title = cc.title;
            print_status("Compiling", cc.title);
        }
        print_progress("Building", i, indices.size());

        cc.compile();

        auto &fingerprints = fingerprint_of(fingerprint_map, cc.directory);

        // hash_depfiles again on non module TU
        if (cc.command_pcm.empty() && cc.file != "__dummy__.c") {
            const_cast<CompileCommand &>(cc).fp.deps =
                f("{:016x}", hash_depfiles(hash_history, fs::path(cc.directory) / cc.depfile));
        }

        fingerprints[cc.output] = cc.fp;
    }

    print_progress("Building", indices.size(), indices.size());
    print_end_progress();
}
