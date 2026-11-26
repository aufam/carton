module;

#include <string>
#include <vector>
#include <unordered_map>
#include <cstdint>

export module carton:compile_command;
import :fingerprint;
import cpx;

export struct CompileCommand {
    std::string file;
    std::string directory;
    std::string command;
    std::string output;

    static constexpr std::tuple __field_tags__{
        cpx::field<&CompileCommand::file>      = "file      , omitempty",
        cpx::field<&CompileCommand::directory> = "directory , omitempty",
        cpx::field<&CompileCommand::command>   = "command   , omitempty",
        cpx::field<&CompileCommand::output>    = "output    , omitempty",
    };

    std::string              depfile;
    std::vector<std::string> modnames;
    std::string              command_pcm;
    std::string              title;
    Fingerprint              fp;
    bool                     is_done = false;
    bool                     is_ar   = false;

    void compile() const;

    static void compile_multi(
        std::unordered_map<std::string, std::unordered_map<std::string, Fingerprint>> &fingerprint_map,
        std::unordered_map<std::string, uint64_t>                                     &hash_history,
        const std::vector<CompileCommand>                                             &commands
    );
};
