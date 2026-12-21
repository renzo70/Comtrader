#ifndef COMTRADER_IO_MATREADER_HPP
#define COMTRADER_IO_MATREADER_HPP

#include <filesystem>
#include <string>

#include "core/Json.hpp"

namespace io {

namespace fs = std::filesystem;
using ctjson::Json;

// A MATLAB file (.mat) of waveforms: what `save` writes in the formats of
// MATLAB 5 to 7 (-v6, -v7, the default, its variables compressed) and the
// older -v4, from MATLAB, Simulink, Octave or SciPy (scipy.io.savemat).
//
// What it takes:
//  - vectors of numbers (double, single, integers) and of logicals, each a
//    channel by its name; a matrix of samples by columns (the longer side is
//    the time) a channel of each column, NAME_1, NAME_2...;
//  - structures, field by field (NAME.FIELD), and Simulink's "structure with
//    time" (To Workspace, a Scope): its time, and each of its signals by its
//    label, or its block's name;
//  - the time: a vector named t, time or tout as long as the channels, in
//    seconds, one rate (as a CSV's time: a gap or two rates are refused); or,
//    with none, the rate in a number named fs (Fs, sample_rate...) or the
//    step in one named dt (Ts...); or the rate given;
//  - the system frequency in a number named f0 (fn, line_frequency...);
//  - digital channels: logicals, and vectors of 0 and 1 holding both.
// Channels of another length than the time's, complex numbers, cells of
// text and MATLAB objects are passed over, and the store's meta says which
// (meta.source.skipped). A MATLAB 7.3 file is HDF5, another format: the
// error asks for it saved with -v7. Objects (timeseries, timetable, a
// Simulink Dataset) are not read: their numbers as vectors are.
//
// Read once into a canonical store, like a .cev or a CSV.
class MatReader {
public:
    static bool matches(const std::string& path);   // .mat
    // Write the store into record_dir; returns its meta. sample_rate (Hz):
    // the rate of a file with no time vector and no rate in it.
    static Json import(const std::string& path, const std::string& record, const fs::path& record_dir,
                       double sample_rate = 0.0);
};

}  // namespace io

#endif  // COMTRADER_IO_MATREADER_HPP
