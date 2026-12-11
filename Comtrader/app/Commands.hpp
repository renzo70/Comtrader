#ifndef COMTRADER_APP_COMMANDS_HPP
#define COMTRADER_APP_COMMANDS_HPP

#include "app/Cli.hpp"

namespace commands {

int init(const cli::Args& args);
int status(const cli::Args& args);

int open(const cli::Args& args);
int info(const cli::Args& args);
int channels(const cli::Args& args);

int select(const cli::Args& args);
int window(const cli::Args& args);
int samples(const cli::Args& args);
int rm(const cli::Args& args);

int import(const cli::Args& args);

int stats(const cli::Args& args);
int compare(const cli::Args& args);
int phasor(const cli::Args& args);
int impedance(const cli::Args& args);
int locate(const cli::Args& args);
int intervals(const cli::Args& args);
int note(const cli::Args& args);
int events(const cli::Args& args);
int timing(const cli::Args& args);
int soe(const cli::Args& args);

int align(const cli::Args& args);
int sequence(const cli::Args& args);
int power(const cli::Args& args);

int exportCmd(const cli::Args& args);

int table(const cli::Args& args);
int plot(const cli::Args& args);
int look(const cli::Args& args);

}  // namespace commands

#endif  // COMTRADER_APP_COMMANDS_HPP
