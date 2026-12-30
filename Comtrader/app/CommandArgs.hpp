#ifndef COMTRADER_APP_COMMAND_ARGS_HPP
#define COMTRADER_APP_COMMAND_ARGS_HPP

#include <string>
#include <vector>

#include "core/Json.hpp"

// What each command takes, for `comtrader help --json` (app/CommandArgs.cpp).
namespace cmdargs {

using ctjson::Json;

// A positional argument or an option of a command.
struct Arg {
    bool positional = false;
    const char* name = "";   // "--window", "-o"; a positional's name as the usage writes it ("REC")
    const char* alias = "";  // other spellings of an option, '|' between them ("--out")
    const char* value = "";  // an option's value as the usage writes it ("A,B"); none for a switch
    const char* type = "";   // switch, word, number, integer, text, path, id, record, channel
    const char* alt = "";    // other types the value may be, '|' between them
    const char* words = "";  // the words a value may be, '|' between them: all of them for a word, else besides its type
    const char* help = "";
    bool list = false;       // several, with commas between them, in one argument
    int size = 0;            // a list of exactly that many
    bool required = false;
    bool repeat = false;     // a positional: several of them; an option: given more than once

    Arg aka(const char* a) const { Arg r = *this; r.alias = a; return r; }
    Arg oneOf(const char* w) const { Arg r = *this; r.words = w; return r; }
    Arg orWords(const char* w) const { Arg r = *this; r.words = w; return r; }
    Arg orType(const char* t) const { Arg r = *this; r.alt = t; return r; }
    Arg csv() const { Arg r = *this; r.list = true; return r; }
    Arg of(int n) const { Arg r = *this; r.list = true; r.size = n; return r; }
    Arg req() const { Arg r = *this; r.required = true; return r; }
    Arg many() const { Arg r = *this; r.repeat = true; return r; }
};

// A command's arguments, or null for a command there is not.
const std::vector<Arg>* of(const std::string& command);

// "positionals" and "options" of a command, put in its entry of help --json.
void put(Json& item, const std::string& command);

// The options every command takes (--json, --help).
Json common();

// The types a value has, each told in a line.
Json types();

}  // namespace cmdargs

#endif  // COMTRADER_APP_COMMAND_ARGS_HPP
