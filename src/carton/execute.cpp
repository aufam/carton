module;

#include <spdlog/spdlog.h>
#include <chrono>
#include <unordered_set>

module carton;
import cpx;
import cpx.yy_json;

void printtree(
    const std::vector<Target *> &targets, std::unordered_set<Target *> &history, std::string prefix = "", bool root = true
) {
    for (size_t i = 0; i < targets.size(); ++i) {
        auto *t    = targets[i];
        bool  last = i + 1 == targets.size();

        if (root && i > 0)
            fmt::println("");

        fmt::println("{}{}{}", prefix, root ? "" : (last ? "└── " : "├── "), t->output_name);

        if (!history.contains(t)) {
            history.emplace(t);

            printtree(t->dependencies, history, prefix + (root ? "" : (last ? "    " : "│   ")), false);
        }
    }
}

int Carton::execute(Cli &cli) {
    const bool run   = cli.run.has_value();
    const bool build = cli.build.has_value();

    const bool release = run ? cli.run->release : build ? cli.build->release : cli.release;
    const bool static_ = run ? cli.run->static_ : build ? cli.build->static_ : cli.static_;

    const auto &profile             = release ? this->profiles.release : this->profiles.dev;
    const auto &features            = build ? cli.build->features : cli.features;
    const bool  no_default_features = build ? cli.build->no_default_features : cli.no_default_features;

    const auto pretty_two_spaces = cpx::yy_json::write_flag::pretty_two_spaces;
    const auto sanitizer_flag    = profile.sanitize.empty() ? "" : f("-fsanitize={}", fmt::join(profile.sanitize, ","));

    cache->common_flags =
        f( //
            "{} -O{} {} {} {} {}",
            profile.debug ? "-g" : "-DNDEBUG",
            profile.opt_level,
            profile.lto ? "-flto" : "",
            sanitizer_flag,
            profile.arch.empty() ? "" : "-march=" + profile.arch,
            fmt::join(profile.flags, " ")
        );
    cache->common_link_flags =
        f( //
            "{} {} {} {}",
            profile.debug ? "-g"
            : static_     ? "-static"
                          : "",
            profile.lto ? "-flto" : "",
            sanitizer_flag,
            fmt::join(profile.link_flags, " ")
        );
    cache->cppm_standard = std::max(20, package.edition);

    std::vector<Target *> targets;

    // TODO: skip download
    const auto start = std::chrono::steady_clock::now();

    print_status("Configuring", fmt::format("{}{}", package.name, package.version.empty() ? "" : " v" + package.version));
    try {
        auto ts = configure_package(profile, fs::current_path().string(), features, !no_default_features);
        push_unique(targets, ts);
    } catch (std::exception &e) {
        spdlog::error("Failed to configure: {}", e.what());
        return 1;
    }

    try {
        auto ts = configure_bins(profile);
        push_unique(targets, ts);
    } catch (std::exception &e) {
        spdlog::error("Failed to configure binaries: {}", e.what());
        return 1;
    }
    print_end_progress();

    if (cli.clean.has_value()) {
        targets.front()->clean(profile, *cache);
        return 0;
    }

    auto &ccs = cache->compile_commands;
    auto  of  = std::ofstream("./compile_commands.json");
    of << cpx::yy_json::dump(ccs, pretty_two_spaces);

    if (!cache->bmi_error.empty()) {
        fmt::println(stderr, "{}", cache->bmi_error);
        return 1;
    }

    auto &fp_map    = cache->fingerprint_map;
    auto  fp_update = [&]() {
        for (auto &[dir, fp] : fp_map) {
            Fingerprint::dump(fp, dir);
        }
    };

    if (build || run) {
        try {
            CompileCommand::compile_multi(fp_map, cache->hash_history, ccs);
        } catch (std::exception &e) {
            fp_update();
            spdlog::error("Failed to compile: {}", e.what());
            return 1;
        }
    }
    fp_update();

    std::string profile_info = profile.opt_level == 0 ? "unoptimized" : "optimized";
    if (profile.debug)
        profile_info += " + debuginfo";
    if (!profile.sanitize.empty())
        profile_info += f(" + sanitize({})", fmt::join(profile.sanitize, ","));
    std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
    print_status("Finished", f("`{}` profile [{}] target(s) in {:.2f}", profile.name, profile_info, elapsed.count()));

    if (cli.tree) {
        std::unordered_set<Target *> history;
        printtree(targets, history);
    }

    if (run)
        try {
            return this->run(*cli.run);
        } catch (std::exception &e) {
            spdlog::error("Failed to run: {}", e.what());
            return 1;
        }

    // TODO: manifest
    // TODO: clean
    // TODO: tidy

    return 0;
}
