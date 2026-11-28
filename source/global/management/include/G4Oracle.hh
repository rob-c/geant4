// Ceiling oracles (measurement only, off by default, NOT physics preserving).
//
// Each oracle makes one cost centre free so its total cost can be measured by
// differencing retired instructions against a normal run. They exist to bound
// what a subsystem could ever be worth, never to claim a speedup.
#ifndef G4Oracle_hh
#define G4Oracle_hh 1

#include <cstdlib>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>

namespace G4Oracle
{
inline bool Enabled(const char* name)
{
  // Cache per NAME, not per function. A single function-local static here would
  // be shared by every oracle query -- EmSamplingFree() and ProfileProc() are
  // called from the same translation unit, so whichever ran first decided the
  // answer for both, and G4OPT_PROFILE_PROC silently read as unset. Keyed on the
  // name, and the map is leaked so there is no destruction-order hazard.
  static std::map<std::string, bool>* cache = new std::map<std::string, bool>();
  const std::string key(name ? name : "");
  auto it = cache->find(key);
  if (it != cache->end()) return it->second;
  const bool on = (std::getenv(key.c_str()) != nullptr);
  (*cache)[key] = on;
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

// G4OPT_PROFILE_PROC=1  -- inclusive per-process accounting
//
// Not an oracle: it does not change what the simulation does, it measures it.
// Every G4VEmProcess/G4VEnergyLossProcess PostStepDoIt is timed with an RAII
// guard, which covers all return paths, and the totals are printed when the
// process exits as a share of the summed EM time. This is the only method that
// covers processes that cannot be ablated (photoelectric, conversion, the
// energy-loss processes), because nothing is removed.
//
// Caveat: this measures wall time inside the call, so it includes the model
// sampling, the secondary bookkeeping and whatever cache traffic they cause;
// it is inclusive by design. Two clock reads per call add ~0.1% overhead.
struct ProcStat { unsigned long long calls = 0; unsigned long long ns = 0; };
inline std::map<std::string, ProcStat>& ProcTable()
{
  // Intentionally leaked. A namespace-scope map here would be destroyed before
  // ProcReport (which is constructed first), and the reporter's destructor would
  // then read a freed map -- this segfaults at exit. A never-destroyed pointer
  // removes the ordering hazard entirely.
  static std::map<std::string, ProcStat>* table = new std::map<std::string, ProcStat>();
  return *table;
}

inline bool ProfileProc() { return Enabled("G4OPT_PROFILE_PROC"); }

inline void AddProcTime(const char* name, unsigned long long ns)
{
  ProcStat& s = ProcTable()[std::string(name ? name : "?")];
  ++s.calls;
  s.ns += ns;
}

// Printed from an atexit handler rather than a static destructor: Geant4's
// shutdown under a worker-thread run does not reliably reach the destructor of a
// function-local static in a header, whereas atexit handlers run after main and
// before static destruction.
inline void ReportProcTable()
{
  if (!ProfileProc() || ProcTable().empty()) return;
  unsigned long long total = 0;
  for (const auto& kv : ProcTable()) total += kv.second.ns;
  if (total == 0) return;
  // Geant4 redirects worker-thread output, so raw stderr from a process running
  // in a worker is lost. Write to the file named by the variable when it is a
  // path; fall back to stderr only for the "1" shorthand.
  const char* dest = std::getenv("G4OPT_PROFILE_PROC");
  FILE* f = stderr;
  if (dest != nullptr && std::string(dest) != "1") {
    f = std::fopen(dest, "w");
    if (f == nullptr) f = stderr;
  }
  std::fprintf(f, "--- G4OPT_PROFILE_PROC: inclusive time per EM process ---\n");
  std::fprintf(f, "%-24s %14s %10s %8s\n", "process", "ms", "calls", "share");
  for (const auto& kv : ProcTable()) {
    std::fprintf(f, "%-24s %14.1f %10llu %7.2f%%\n", kv.first.c_str(),
                 kv.second.ns / 1e6, kv.second.calls,
                 100.0 * kv.second.ns / total);
  }
  std::fprintf(f, "EM total                 %14.1f ms\n", total / 1e6);
  std::fflush(f);
  if (f != stderr) std::fclose(f);
}

// Construct one of these at the top of a process's PostStepDoIt.
struct ProcTimer
{
  const char* name;
  std::chrono::steady_clock::time_point t0;
  explicit ProcTimer(const char* n) : name(n)
  {
    // Unconditional diagnostic, before the ProfileProc() test: it proves the
    // constructor runs at all. If this file never appears, the guard is not
    // reached; if it appears but the report does not, the problem is ProfileProc
    // or the atexit path instead.
    if (const char* d = std::getenv("G4OPT_PROFILE_PROC")) {
      if (std::string(d) != "1") {
        if (FILE* m = std::fopen(d, "a")) {
          std::fprintf(m, "ctor %s profileProc=%d\n", name ? name : "?",
                       static_cast<int>(ProfileProc()));
          std::fclose(m);
        }
      }
    }
    if (ProfileProc()) {
      static const bool registered = []() {
        std::atexit(&ReportProcTable);
        return true;
      }();
      (void)registered;
      t0 = std::chrono::steady_clock::now();
    }
  }
  ~ProcTimer()
  {
    if (!ProfileProc()) return;
    const auto dt = std::chrono::steady_clock::now() - t0;
    AddProcTime(name, static_cast<unsigned long long>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(dt).count()));
  }
};

// G4OPT_ORACLE_NAV: G4Navigator::ComputeStep accepts the proposed step instead
// of doing a voxel search. Navigation becomes free; tracking survives.
inline bool NavFree() { return Enabled("G4OPT_ORACLE_NAV"); }
}  // namespace G4Oracle

#endif
