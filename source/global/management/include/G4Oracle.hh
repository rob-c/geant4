// Ceiling oracles (measurement only, off by default, NOT physics preserving).
//
// Each oracle makes one cost centre free so its total cost can be measured by
// differencing retired instructions against a normal run. They exist to bound
// what a subsystem could ever be worth, never to claim a speedup.
#ifndef G4Oracle_hh
#define G4Oracle_hh 1

#include <cstdlib>
#include <string>

namespace G4Oracle
{
inline bool Enabled(const char* name)
{
  static const bool on = (std::getenv(name) != nullptr);
  return on;
}

// G4OPT_ORACLE_EM: every G4VEmProcess/G4VEnergyLossProcess PostStepDoIt returns
// without sampling, removing discrete EM energy loss and secondary production.
inline bool EmSamplingFree() { return Enabled("G4OPT_ORACLE_EM"); }

// G4OPT_ORACLE_PROC=<name>[,<name>...]  or  "all"
//
// Skips sampling for the named processes only (matched against
// G4VProcess::GetProcessName(): "compt", "phot", "conv", "eIoni", "eBrem", ...).
// Unlike the whole-EM oracle this is a VALID bound, because one process is a
// small fraction of the work: the step and secondary counts barely move, so the
// program being measured is still the simulation. The delta is what every
// possible optimisation of that process is worth, combined.
inline bool ProcFree(const char* processName)
{
  static const char* list = std::getenv("G4OPT_ORACLE_PROC");
  if (list == nullptr) {
    return false;
  }
  std::string needle(processName);
  std::string hay(list);
  if (hay == "all") {
    return true;
  }
  std::size_t pos = 0;
  while (pos <= hay.size()) {
    std::size_t comma = hay.find(',', pos);
    if (comma == std::string::npos) comma = hay.size();
    if (hay.compare(pos, comma - pos, needle) == 0) return true;
    pos = comma + 1;
  }
  return false;
}

// G4OPT_ORACLE_NAV: G4Navigator::ComputeStep accepts the proposed step instead
// of doing a voxel search. Navigation becomes free; tracking survives.
inline bool NavFree() { return Enabled("G4OPT_ORACLE_NAV"); }
}  // namespace G4Oracle

#endif
