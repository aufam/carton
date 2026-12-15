module;

#include <string>
#include <unordered_map>
#include <vector>
#include <algorithm>
#include <xxhash.h>
#include <reproc++/run.hpp>
#include <spdlog/spdlog.h>

module carton;
import cpx.fmt;
import cpx.yy_json;

static constexpr uint64_t fingerprint_seed = 0x1342702b2f5dd293;

static uint64_t hash64(std::string_view s, XXH3_state_t *state = nullptr) {
    const bool own = !state;

    if (own) {
        state = XXH3_createState();
        XXH3_64bits_reset(state);
    }

    XXH3_64bits_update(state, s.data(), s.size());
    const uint64_t h = XXH3_64bits_digest(state);

    if (own)
        XXH3_freeState(state);

    return h;
}

static uint64_t hash64_combine(uint64_t h, uint64_t v) {
    return h ^ (v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2));
}

static std::vector<std::string> parse_depfile(const fs::path &path) {
    // fmt::println("[DEBUG] opening : {}", path.string());
    std::ifstream in(path);
    // fmt::println("[DEBUG] ok : {}", path.string());
    if (!in) {
        return {};
    }

    std::vector<std::string> result;
    std::string              line;
    std::string              content;

    while (std::getline(in, line)) {
        const bool continued = !line.empty() && line.back() == '\\';

        if (continued)
            line.pop_back();

        content += line;

        if (continued)
            continue;

        const auto colon = content.find(':');
        if (colon != std::string::npos) {
            std::istringstream iss(content.substr(colon + 1));

            std::string dep;
            while (iss >> dep)
                result.push_back(std::move(dep));
        }

        content.clear();
    }

    return result;
}

static uint64_t hash_file(std::unordered_map<std::string, uint64_t> &hash_history, const std::string &file) {
    // cache hit
    if (auto it = hash_history.find(file); it != hash_history.end())
        return it->second;

    std::ifstream in(file, std::ios::binary);
    uint64_t      h = 1469598103934665603ull;
    if (!in)
        return h;

    auto state = XXH3_createState();
    XXH3_64bits_reset(state);
    auto _ = cpx::defer([state]() { XXH3_freeState(state); });
    char buffer[4096];
    while (in.read(buffer, sizeof(buffer)) || in.gcount() > 0) {
        std::string_view chunk(buffer, in.gcount());
        h = hash64_combine(h, hash64(chunk, state));
    }

    hash_history[file] = h;
    return h;
}

static uint64_t hash_modules(Cache &cache, const std::vector<std::string> &modules) {
    uint64_t h = fingerprint_seed;

    for (const auto &module : modules)
        h = hash64_combine(h, hash_file(cache.hash_history, cache.bmi_paths.at(module)));

    return h;
}

uint64_t hash_depfiles(std::unordered_map<std::string, uint64_t> &hash_history, const fs::path &depfile) {
    uint64_t h = fingerprint_seed;

    for (const auto &file : parse_depfile(depfile))
        h = hash64_combine(h, hash_file(hash_history, file));

    return h;
}

static Fingerprint make_fingerprint(Cache &cache, const CompileCommand &cc) {
    Fingerprint fp;

    fp.cmd = f("{:016x}", hash64(cc.command));
    if (cc.file == "__dummy__.c")
        return fp;

    fp.file = f("{:016x}", hash_file(cache.hash_history, cc.file));
    fp.deps = f("{:016x}", hash_depfiles(cache.hash_history, fs::path(cc.directory) / cc.depfile));
    fp.mods = f("{:016x}", hash_modules(cache, cc.modnames));

    return fp;
}

static Fingerprint make_fingerprint_with_bmi(Cache &cache, const CompileCommand &cc, std::string bmi) {
    Fingerprint fp;

    fp.cmd = f("{:016x}", hash64(cc.command_pcm));
    if (cc.file == "__dummy__.c")
        return fp;

    fp.mods = f("{:016x}", hash_file(cache.hash_history, bmi));

    return fp;
}

static Fingerprint make_fingerprint_precompile(Cache &cache, const std::string &precompile_cmd, const CompileCommand &cc) {
    Fingerprint fp;

    fp.cmd = f("{:016x}", hash64(precompile_cmd));
    if (cc.file == "__dummy__.c")
        return fp;

    fp.file = f("{:016x}", hash_file(cache.hash_history, cc.file));
    fp.deps = f("{:016x}", hash_depfiles(cache.hash_history, fs::path(cc.directory) / cc.depfile));
    fp.mods = f("{:016x}", hash_modules(cache, cc.modnames));

    return fp;
}

std::unordered_map<std::string, Fingerprint> &
fingerprint_of(std::unordered_map<std::string, std::unordered_map<std::string, Fingerprint>> &map, const std::string &build_dir) {
    if (auto it = map.find(build_dir); it != map.end())
        return it->second;

    return map[build_dir] = Fingerprint::parse(build_dir);
}

static bool update_fingerprint(
    const std::unordered_map<std::string, Fingerprint> &fingerprints, const std::string &output, const Fingerprint &fp
) {
    if (auto it = fingerprints.find(output); it != fingerprints.end()) {
        auto &cached = it->second;
        return fp.compare(cached);
    }

    return false;
}

static void add_bmi_flags(const Cache &cache, const std::vector<std::string> &modules, std::vector<std::string> &bmi_flags) {
    for (const auto &m : modules) {
        push_unique(bmi_flags, f("-fmodule-file={}='{}'", m, cache.bmi_paths.at(m)));
    }
}

static std::pair<CompileCommand, std::string> make_module_command(
    const Target                                 &self,
    const Profile                                &profile,
    Cache                                        &cache,
    const fs::path                               &build_dir,
    const fs::path                               &mod_path,
    const std::string                            &mod_name,
    const std::vector<std::string>               &bmi_flags,
    std::unordered_map<std::string, Fingerprint> &fingerprints
) {
    CompileCommand cc;

    cc.title     = self.title;
    cc.directory = build_dir.string();
    cc.file      = (self.working_dir / mod_path).string();
    cc.output    = std::to_string(cache.cppm_standard) + "/" + mod_path.string() + ".o";
    cc.depfile   = std::to_string(cache.cppm_standard) + "/" + mod_path.string() + ".d";
    cc.modnames  = self.transitive_modules;

    auto pcm = f("{}-{}.pcm", cache.cppm_standard, mod_name); // full bmi for compiling
    auto bmi = f("{}-{}.bmi", cache.cppm_standard, mod_name); // reduced bmi for -fmodule-file
    std::replace(pcm.begin(), pcm.end(), ':', '-');
    std::replace(bmi.begin(), bmi.end(), ':', '-');

    cc.command =
        f( //
            "{} {} -std=c++{} -fmacro-prefix-map=\"{}\"=\"{}\" {} {} "
            "-o '{}' -c '{}'",
            profile.cxx,
            cache.common_flags,
            cache.cppm_standard,
            self.working_dir,
            self.name,
            fmt::join(self.flags, " "),
            fmt::join(bmi_flags, " "),
            cc.output,
            cc.file
        );

    cc.command_pcm =
        f( //
           // "{} {} -std=c++{} {} {} "
            "{} {} -std=c++{} {} "
            "-o '{}' -c '{}'",
            profile.cxx,
            cache.common_flags,
            cache.cppm_standard,
            // fmt::join(self.flags, " "), // TODO: should not needed here
            fmt::join(bmi_flags, " "), // TODO: should not needed here
            cc.output,
            pcm
        );

    auto precompile_cmd =
        f( //
            "{} {} -std=c++{} -fmacro-prefix-map=\"{}\"=\"{}\" -MMD -MP -MF '{}' {} {} "
            "-x c++-module --precompile -fmodules-reduced-bmi -fmodule-output='{}' -o '{}' '{}'",
            profile.cxx,
            cache.common_flags,
            cache.cppm_standard,
            self.working_dir,
            self.name,
            cc.depfile,
            fmt::join(self.flags, " "),
            fmt::join(bmi_flags, " "),
            bmi,
            pcm,
            cc.file
        );

    auto fp = make_fingerprint_precompile(cache, precompile_cmd, cc);

    auto nochanges = update_fingerprint(fingerprints, bmi, fp) && fs::exists(build_dir / pcm) && fs::exists(build_dir / bmi);

    if (!nochanges) {
        const fs::path output = cc.output;
        const fs::path outdir = output.parent_path();

        fs::create_directories(build_dir / outdir);

        reproc::options opt;
        opt.redirect.out.type = reproc::redirect::pipe;
        opt.redirect.err.type = reproc::redirect::pipe;
        opt.working_directory = cc.directory.c_str();

        spdlog::info("precompiling: {}", mod_path.string());
        std::string errmsg;
        auto [ret, ec] = reproc::run(
            std::vector<std::string_view>{"sh", "-c", precompile_cmd}, opt, reproc::sink::null, reproc::sink::string(errmsg)
        );

        if (ret == 0) {
            fingerprints[bmi] = std::move(fp);
            if (!errmsg.empty())
                fmt::println(stderr, "{}", errmsg);
        } else {
            cache.bmi_error += errmsg;
        }
    }

    return {std::move(cc), std::move(bmi)};
}

static bool output_is_stale(const fs::path &out, const std::vector<std::string> &objects, const Cache &cache) {
    if (!fs::exists(out))
        return true;

    for (const auto &o : objects) {
        auto it = cache.recompiles.find(o);
        if (it != cache.recompiles.end() && it->second)
            return true;
    }

    return false;
}

std::vector<std::string> sort_modules(std::vector<std::string> &files, std::vector<Module> &modules);

static bool configure_modules(
    Target                                       &self,
    const Profile                                &profile,
    Cache                                        &cache,
    const fs::path                               &build_dir,
    std::vector<std::string>                     &bmi_flags,
    std::vector<std::string>                     &objs,
    std::unordered_map<std::string, Fingerprint> &fingerprints
) {
    bool recompile = false;

    std::vector<std::string> transitive_names;
    std::vector<Module>      modules;

    for (fs::path mod : self.mod) {
        const auto fullpath = (self.working_dir / mod).string();
        const auto hashed   = f("{:016x}", hash_file(cache.hash_history, fullpath));

        auto &fp = fingerprints[mod.string()];

        if (fp.file != hashed) {
            const auto cc =
                f( //
                    "{} {} -std=c++{} -x c++-module {} -c '{}'",
                    profile._module_compiler,
                    cache.common_flags,
                    cache.cppm_standard,
                    fmt::join(self.flags, " "),
                    fullpath
                );

            reproc::options opt;
            opt.redirect.out.type = reproc::redirect::pipe;
            opt.redirect.err.type = reproc::redirect::pipe;
            opt.working_directory = self.working_dir.c_str();

            std::string json;
            std::string errmsg;
            auto [status, ec] = reproc::run(
                std::vector<std::string>{"sh", "-c", f("{} -format=p1689 -- {}", profile._module_scanner, cc)},
                opt,
                reproc::sink::string(json),
                reproc::sink::string(errmsg)
            );

            if (status != 0 || ec) {
                fmt::println(stderr, "{}", errmsg);
                throw ferr("clang-scan-deps failed: file={:?} cc={:?}: {}", mod.string(), cc, errmsg);
            }

            auto p = cpx::yy_json::parse<p1689>(json);

            fp.file            = hashed;
            fp.module_.name    = p.name();
            fp.module_.imports = p.deps();
        }

        modules.push_back(fp.module_);
    }

    self.modules = sort_modules(self.mod, modules);

    for (size_t i = 0; i < self.mod.size(); ++i) {
        const auto &mod_path = self.mod[i];
        const auto &mod_name = self.modules[i];

        auto [cc, bmi] = make_module_command(self, profile, cache, build_dir, mod_path, mod_name, bmi_flags, fingerprints);
        push_unique(cc.modnames, transitive_names);

        cache.mod_paths[mod_name] = cc.file;
        cache.bmi_paths[mod_name] = (build_dir / bmi).string();

        cc.fp = make_fingerprint_with_bmi(cache, cc, cache.bmi_paths.at(mod_name));

        cc.is_done = update_fingerprint(fingerprints, cc.output, cc.fp) && fs::exists(build_dir / cc.output);
        recompile  = recompile || !cc.is_done;

        objs.push_back((build_dir / cc.output).string());
        cache.compile_commands.push_back(std::move(cc));

        push_unique(bmi_flags, f("-fmodule-file={}='{}'", mod_name, cache.bmi_paths.at(mod_name)));
        push_unique(transitive_names, mod_name);
    }

    return recompile;
}

static CompileCommand make_source_command(
    const Target                   &self,
    const Profile                  &profile,
    const Cache                    &cache,
    const fs::path                 &build_dir,
    const fs::path                 &entry,
    const std::vector<std::string> &bmi_flags
) {
    CompileCommand cc;

    cc.title     = self.title;
    cc.directory = build_dir.string();
    cc.output    = entry.string() + ".o";
    cc.depfile   = entry.string() + ".d";
    cc.file      = (self.working_dir / entry).string();

    const auto ext = entry.extension();

    if (ext == ".cpp" || ext == ".cxx" || ext == ".cc" || ext == ".mm") {
        int         cpp_standard = self.edition;
        std::string flags_bmi;

        if (profile._module_support && self.edition >= 20) {
            // TODO: scan the file if it is module related
            cpp_standard = cache.cppm_standard;
            flags_bmi    = f("{}", fmt::join(bmi_flags, " "));

            cc.output  = std::to_string(cpp_standard) + "/" + cc.output;
            cc.depfile = std::to_string(cpp_standard) + "/" + cc.depfile;

            push_unique(cc.modnames, self.transitive_modules);
            push_unique(cc.modnames, self.modules);
        }

        cc.command =
            f( //
                "{} {} -std=c++{} -fmacro-prefix-map=\"{}\"=\"{}\" -MMD -MP -MF '{}' "
                "{} {} -o '{}' -c '{}'",
                profile.cxx,
                cache.common_flags,
                cpp_standard,
                self.working_dir,
                self.name,
                cc.depfile,
                fmt::join(self.flags, " "),
                flags_bmi,
                cc.output,
                cc.file
            );

    } else if (ext == ".c" || ext == ".s" || ext == ".asm" || ext == ".S" || ext == ".m") {
        cc.command =
            f( //
                "{} {} -fmacro-prefix-map=\"{}\"=\"{}\" -MMD -MP -MF '{}' "
                "{} -o '{}' -c '{}'",
                profile.c,
                cache.common_flags,
                self.working_dir,
                self.name,
                cc.depfile,
                fmt::join(self.flags, " "),
                cc.output,
                cc.file
            );
    }

    return cc;
}

static bool configure_sources(
    Target                                             &self,
    const Profile                                      &profile,
    Cache                                              &cache,
    const fs::path                                     &build_dir,
    const std::vector<std::string>                     &bmi_flags,
    std::vector<std::string>                           &objs,
    const std::unordered_map<std::string, Fingerprint> &fingerprints
) {
    bool recompile = false;

    for (const auto &entry : self.src) {
        auto cc = make_source_command(self, profile, cache, build_dir, entry, bmi_flags);

        if (cc.command.empty())
            continue;

        cc.fp = make_fingerprint(cache, cc);

        cc.is_done = update_fingerprint(fingerprints, cc.output, cc.fp) && fs::exists(build_dir / cc.output);
        recompile  = recompile || !cc.is_done;

        objs.push_back((build_dir / cc.output).string());
        cache.compile_commands.push_back(std::move(cc));
    }

    return recompile;
}

static bool configure_output(
    Target                                             &self,
    const Profile                                      &profile,
    Cache                                              &cache,
    const fs::path                                     &build_dir,
    const std::vector<std::string>                     &objs,
    std::string_view                                    type,
    bool                                                recompile,
    const std::unordered_map<std::string, Fingerprint> &fingerprints,
    std::vector<std::string>                           &archive_objects,
    bool                                                is_module = false
) {
    CompileCommand cc;

    cc.title     = self.title;
    cc.directory = build_dir.string();
    cc.file      = "__dummy__.c";

    if (type == "exe") {
        cc.output = self.output_name;
        cc.command =
            f( //
                "{} -o \"{}\" {} {} {} {}",
                profile.cxx,
                cc.output,
                cache.common_link_flags,
                fmt::join(self.link_flags, " "),
                objs.empty() ? "" : f("\"{}\"", fmt::join(objs, "\" \"")),
                self.link_objects.empty() ? "" : f("\"{}\"", fmt::join(self.link_objects, "\" \""))
            );

        self.executable = (build_dir / cc.output).string();
    } else if (type == "dyn") {
        cc.output = "lib" + self.output_name + ".so";
        cc.command =
            f( //
                "{} -shared -o \"{}\" {} {} {} {}",
                profile.cxx,
                cc.output,
                cache.common_link_flags,
                fmt::join(self.link_flags, " "),
                objs.empty() ? "" : f("\"{}\"", fmt::join(objs, "\" \"")),
                self.link_objects.empty() ? "" : f("\"{}\"", fmt::join(self.link_objects, "\" \""))
            );
    } else {
        if (objs.empty())
            return false;

        cc.is_ar  = true;
        cc.output = "lib" + self.output_name;
        if (is_module)
            cc.output += f(".std{}", cache.cppm_standard);
        cc.output += ".a";
        cc.command = f("{} rcs '{}' '{}'", profile.ar, cc.output, fmt::join(objs, "' '"));

        push_unique(archive_objects, f("{}", (build_dir / cc.output).string()), true);
    }

    if (!recompile)
        recompile = output_is_stale(build_dir / cc.output, self.link_objects, cache);

    cc.fp      = make_fingerprint(cache, cc);
    cc.is_done = update_fingerprint(fingerprints, cc.output, cc.fp) && !recompile;

    cache.recompiles[(build_dir / cc.output).string()] = !cc.is_done;

    cache.compile_commands.push_back(std::move(cc));
    return !cc.is_done;
}

void Target::configure(const Profile &profile, Cache &cache, std::string_view type) {
    spdlog::trace("target configure before {}", *this);

    const auto build_dir = fs::path(cache.directory) / "build" / profile.name / output_dir;
    fs::create_directories(build_dir);

    auto &fingerprints = fingerprint_of(cache.fingerprint_map, build_dir);

    std::vector<std::string> objs;
    std::vector<std::string> archive_objects;
    std::vector<std::string> bmi_flags;
    add_bmi_flags(cache, transitive_modules, bmi_flags);

    bool recompile  = false;
    bool has_module = profile._module_support && !mod.empty();
    if (has_module) {
        recompile |= configure_modules(*this, profile, cache, build_dir, bmi_flags, objs, fingerprints);
    }

    recompile |= configure_sources(*this, profile, cache, build_dir, bmi_flags, objs, fingerprints);
    configure_output(*this, profile, cache, build_dir, objs, type, recompile, fingerprints, archive_objects, has_module);

    push_unique(link_objects, archive_objects, true);

    spdlog::trace("target configure after {}", *this);
}
