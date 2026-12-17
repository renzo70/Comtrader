#ifndef COMTRADER_APP_FILEMODE_HPP
#define COMTRADER_APP_FILEMODE_HPP

#include <string>
#include <vector>

#include "app/Cli.hpp"

namespace app {

// A record given as its file (fault.cfg, fault.cff, run.pl4, event.cev) to a
// command that reads one record: the command runs on a project of its own,
// made for it in a temporary directory and removed after it, whatever
// project the working directory holds. The file's name, without its
// extension, stands for the record. Nothing is left behind but what the
// command writes (a look's page). Returns -1 when no argument is a record
// file: then the command runs as it is.
int runOnFiles(const std::vector<std::string>& tokens, int (*cmd)(const cli::Args&));

// How to name a record to the user in a hint ("comtrader soe X"): the file it
// came from while a command runs on a file, else the alias itself.
std::string recordArg(const std::string& alias);
bool onFiles();     // the command runs on a file's own project

}  // namespace app

#endif  // COMTRADER_APP_FILEMODE_HPP
