#include "app/Commands.hpp"

#include <exception>
#include <iostream>
#include <vector>

#include "app/Project.hpp"

namespace commands {

using app::Project;
using cli::Args;
using ctjson::Json;
namespace fs = std::filesystem;

int init(const Args& args) {
    const bool json = args.json();
    try {
        const Project project = Project::create(fs::current_path());
        Json response = cli::ok();
        response.put("dir", project.dir().string());
        if (json) {
            return cli::emit(response, true);
        }
        std::cout << "Initialized empty comtrader project in " << project.dir().string() << '\n';
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "init"), json);
    }
}

int status(const Args& args) {
    const bool json = args.json();
    try {
        std::optional<Project> project = Project::discover();
        if (!project) {
            return cli::emit(cli::fail("not a comtrader project (run 'comtrader init')", "status"), json);
        }

        const Json& session = project->session();
        if (json) {
            Json response = session;  // copy the model and stamp it
            response.put("ok", true);
            response.put("dir", project->dir().string());
            return cli::emit(response, true);
        }

        // Text summary.
        std::vector<std::string> record_names;
        if (const Json* records = session.getValue("records"); records && records->isObject()) {
            for (const auto& [name, value] : records->objectItems()) {
                (void)value;
                record_names.push_back(name);
            }
        }
        const std::string active = session.getString("active", "");
        std::string mode = "none";
        if (const Json* alignment = session.getValue("alignment")) {
            mode = alignment->getString("mode", "none");
        }
        std::size_t analog = 0, digital = 0, derived = 0;
        std::vector<double> window;
        if (const Json* selection = session.getValue("selection")) {
            analog = selection->getStringArray("channels").size();
            digital = selection->getStringArray("digital").size();
            derived = selection->getStringArray("derived").size();
            window = selection->getDoubleArray("window");
        }

        std::cout << "project:   " << project->dir().string() << '\n';
        std::cout << "records:   " << record_names.size();
        for (std::size_t i = 0; i < record_names.size(); ++i) {
            std::cout << (i == 0 ? "  [" : ", ") << record_names[i];
        }
        std::cout << (record_names.empty() ? "" : "]") << '\n';
        std::cout << "active:    " << (active.empty() ? "(none)" : active) << '\n';
        std::cout << "alignment: " << mode << '\n';
        std::cout << "selection: analog=" << analog << " digital=" << digital
                  << " derived=" << derived << '\n';
        std::cout << "window:    ";
        if (window.size() >= 2) {
            std::cout << "[" << window[0] << ", " << window[1] << "]\n";
        } else {
            std::cout << "full\n";
        }
        return 0;
    } catch (const std::exception& ex) {
        return cli::emit(cli::fail(ex.what(), "status"), json);
    }
}

}  // namespace commands
