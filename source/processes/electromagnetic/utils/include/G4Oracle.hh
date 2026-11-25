// Ceiling oracles (measurement only, off by default, NOT physics preserving).
//
// Each oracle makes one cost centre free so its total cost can be measured by
// differencing retired instructions against a normal run. They exist to bound
// what a subsystem could ever be worth, never to claim a speedup.
#ifndef G4Oracle_hh
#define G4Oracle_hh 1

#include <cstdlib>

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
}  // namespace G4Oracle

#endif
