module;

#include <CLI/CLI.hpp>
#include <nuxe/macros.h>
#include <print>
#include <string>

export module nuxe.cli.inspect_map;

import nuxe.cli.diagnostics;
import nuxe.format.msb;
import nuxe.io.file;
import nlohmann.json;

export namespace nuxe::cli {

struct inspect_map_command {
    std::string path;
    std::string game;

    fn run(const diagnostics &diagnostics) const -> int {
        const let bytes = read_file(path);
        if (!bytes) {
            diagnostics.report(bytes.error(), path);
            return 1;
        }
        const let parts = parse_msb_parts(
            *bytes, game == "ds1" ? msb_format::dark_souls
                                  : msb_format::dark_souls2_scholar);
        if (!parts) {
            diagnostics.report(parts.error(), path);
            return 1;
        }
        let entries = nlohmann::json::array();
        for (const let &part : *parts) {
            entries.push_back(
                {{"offset", part.offset},
                 {"name", part.name},
                 {"type", part.type},
                 {"model_index", part.model_index},
                 {"position", part.position},
                 {"rotation_degrees", part.rotation},
                 {"scale", part.scale},
                 {"entity_id", part.entity_id ? nlohmann::json(*part.entity_id)
                                              : nlohmann::json(nullptr)}});
        }
        std::println(
            "{}", nlohmann::json{{"format", game}, {"parts", entries}}.dump(2));
        return 0;
    }

    fn attach(CLI::App &app, int &exit_code, const diagnostics &diagnostics)
        -> void {
        let *command = app.add_subcommand("inspect-map",
                                          "export uncompressed PC DS1/DSR or "
                                          "DS2 Scholar MSB placements as JSON");
        command->add_option("path", path, "path to an uncompressed MSB")
            ->required();
        command->add_option("--game", game, "ds1 or ds2-scholar")
            ->required()
            ->check(CLI::IsMember({"ds1", "ds2-scholar"}));
        command->callback(
            [this, &exit_code, &diagnostics] { exit_code = run(diagnostics); });
    }
};

} // namespace nuxe::cli
