#ifndef COMTRADER_IO_POWERFACTORYREADER_HPP
#define COMTRADER_IO_POWERFACTORYREADER_HPP

#include <filesystem>
#include <string>

#include "core/Json.hpp"

namespace io {

namespace fs = std::filesystem;
using ctjson::Json;

// A DIgSILENT PowerFactory simulation's results, as its Results Export
// (ComRes) writes them in text (.csv, or .txt with tabs): a row of the
// object of each column, a row of its variable and unit, then the samples,
//     Study Cases\Study Case\All calculations.ElmRes,Grid\G1.ElmSym,...
//     "b:tnow in s","s:speed in p.u.",...
//     0.000000,1.000000,...
// with the separator and decimal mark of the computer that wrote it. The
// first column is the time (b:tnow). A channel is named OBJECT.variable,
// the object's name without its path and class (Grid\G1.ElmSym: G1), the
// variable without its kind (s:speed: speed; a ':' in it becomes '_',
// m:U1l:bus1: U1l_bus1); its unit is what follows " in ".
//
// The time is the simulation's own steps: after an event the next step
// may fall off the grid of the others, and an instant may come twice
// (before and after the event). The store keeps one constant step: the
// samples are put on the grid of the step most of them have, from the first
// time, each value interpolated between the two around it (a digital holds
// its last state); an instant written twice keeps its second value, after
// the event. meta.source.resampled says how many samples were off the grid.
// The system frequency is not in the file: it is measured, or given.
class PowerFactoryReader {
public:
    // a .csv, .txt or .tsv whose header is PowerFactory's
    static bool matches(const std::string& path);
    static Json import(const std::string& path, const std::string& record, const fs::path& record_dir);
};

}  // namespace io

#endif  // COMTRADER_IO_POWERFACTORYREADER_HPP
