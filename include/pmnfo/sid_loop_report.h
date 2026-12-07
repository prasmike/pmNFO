#pragma once

#include <string>

namespace pmnfo {

// --test-sid-loops: measures every subtune of every .sid file in `dir` with the SID loop probe
// (even those the database knows) and compares the result with the HVSC database at `db_path`
// (may be empty). `rate` is the probe sample rate. Returns the report text; `ok` is false when
// the directory or the database cannot be read.
std::wstring
sid_loop_report(const std::wstring& db_path, const std::wstring& dir, unsigned rate, bool& ok);

} // namespace pmnfo
