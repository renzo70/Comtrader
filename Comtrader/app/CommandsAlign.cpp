#include "app/Commands.hpp"

#include <exception>
#include <iostream>
#include <limits>
#include <string>
#include <vector>

#include "app/Helpers.hpp"
#include "app/Project.hpp"

namespace commands {

using app::Project;
using cli::Args;
using ctjson::Json;
using namespace cmdutil;

int align(const Args& args) {
    const bool json = args.json();
    std::optional<Project> project = Project::discover();
    if (!project) {
        return cli::emit(cli::fail("not a comtrader project (run 'comtrader init')", "align"), json);
    }
    try {
        Json& session = project->session();
        Json alignment = session.contains("alignment") ? *session.getValue("alignment") : Json::object();
        Json offsets = alignment.contains("offsets") ? *alignment.getValue("offsets") : Json::object();

        const std::string set = args.value("--set", "");
        const std::string by = args.value("--by", "");

        std::string mode;
        std::string history;
        if (!set.empty()) {
            // Manual: set one record's offset.
            if (!hasRecord(*project, set)) {
                return cli::emit(cli::fail("record not found: " + set, "align"), json);
            }
            const double off = std::stod(args.value("--offset", "0"));
            offsets.put(set, off);
            mode = "manual";
            history = "align --set " + set + " --offset " + args.value("--offset", "0");
        } else if (by == "abs-time" || by == "trigger") {
            const std::vector<std::string> records = recordNames(*project);
            if (records.empty()) {
                return cli::emit(cli::fail("no records to align", "align"), json);
            }
            // Collect absolute first-sample / trigger times.
            std::vector<double> first(records.size()), trigger(records.size());
            double project_t0 = std::numeric_limits<double>::max();
            for (std::size_t i = 0; i < records.size(); ++i) {
                const Json meta = metaFromStore(*project, records[i]);
                const Json* ts = meta.getValue("timestamps");
                first[i] = ts ? parseTimestamp(ts->getString("first_sample", "")) : 0.0;
                trigger[i] = ts ? parseTimestamp(ts->getString("trigger", "")) : 0.0;
                project_t0 = std::min(project_t0, first[i]);
            }
            for (std::size_t i = 0; i < records.size(); ++i) {
                double off = 0.0;
                if (by == "abs-time") {
                    off = first[i] - project_t0;           // local 0 -> project time
                } else {
                    off = -(trigger[i] - first[i]);          // put each trigger at project t=0
                }
                offsets.put(records[i], off);
            }
            mode = by;
            if (by == "abs-time") {
                alignment.put("project_t0", project_t0);
            }
            history = "align --by " + by;
        } else {
            return cli::emit(
                cli::fail("usage: align --by abs-time|trigger | --set REC --offset O", "align"), json);
        }

        alignment.put("mode", mode);
        alignment.put("offsets", offsets);
        session.put("alignment", alignment);
        project->appendHistory(history);
        project->save();

        Json response = cli::ok();
        response.put("mode", mode);
        response.put("offsets", offsets);
        if (json) {
            return cli::emit(response, true);
        }
        std::cout << "alignment: " << mode << '\n';
        for (const auto& [rec, off] : offsets.objectItems()) {
            std::cout << "  " << rec << ": " << off.asDouble() << " s\n";
        }
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "align"), json);
    }
}

}  // namespace commands
