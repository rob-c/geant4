// Ceiling oracles (measurement only, off by default, NOT physics preserving).
//
// Each oracle makes one cost centre free so its total cost can be measured by
// differencing retired instructions against a normal run. They exist to bound
// what a subsystem could ever be worth, never to claim a speedup.
#ifndef G4Oracle_hh
#define G4Oracle_hh 1

#include <cstdlib>
#include <chrono>
#include <ctime>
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
inline bool EmSamplingFree()
{
  static const bool on = (std::getenv("G4OPT_ORACLE_EM") != nullptr);
  return on;
}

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
// Keyed on the name pointer, not std::string: ProcTimer runs once per step, and
// constructing a string for the map lookup millions of times dominated the cost
// (it turned a 30 s run into 10 minutes). The names passed in are string
// literals, so the pointer is a stable identity. Leaked on purpose -- no
// destruction-order hazard at exit.
using ProcMap = std::map<const char*, ProcStat>;
inline ProcMap& ProcTable()
{
  static ProcMap* table = new ProcMap();
  return *table;
}

inline bool ProfileProc()
{
  // Own static, not a shared cache: these run once per step, so it must be both
  // correct and a single load.
  static const bool on = (std::getenv("G4OPT_PROFILE_PROC") != nullptr);
  return on;
}

inline void AddProcTime(const char* name, unsigned long long ns)
{
  // Straight into the global table. The key is the literal pointer, so this is a
  // pointer comparison, not a string construction -- ProcTimer runs once per
  // step and a std::string here turned a 30 s run into 10 minutes. Single
  // threaded only, which is what these measurements are.
  ProcStat& s = ProcTable()[name];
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
    std::fprintf(f, "%-24s %14.1f %10llu %7.2f%%\n", kv.first,
                 kv.second.ns / 1e6, kv.second.calls,
                 100.0 * kv.second.ns / total);
  }
  std::fprintf(f, "EM total                 %14.1f ms\n", total / 1e6);
  std::fflush(f);
  if (f != stderr) std::fclose(f);
}

// Construct one of these at the top of a process's PostStepDoIt. When the
// guard is used at step granularity (millions of calls) the clock reads dominate
// the measurement, so only every Nth construction actually reads the clock and
// the result is scaled by N. That is an unbiased estimate of mean per-call cost
// and costs ~2 ns instead of ~60 ns per call. G4OPT_PROFILE_STRIDE sets N.
struct ProcTimer
{
  const char* name;
  bool active = false;
  // Wall clock, deliberately. CLOCK_THREAD_CPUTIME_ID was tried to cancel load
  // sensitivity and gave 1-6% MAD, but it inflated by ~7x (navigation read 24%
  // against 3.3% by wall, and three phases summed to 154%): macOS resolves thread
  // CPU time far too coarsely for a few-hundred-nanosecond body, so every sample
  // quantises upward. Wall clock has nanosecond resolution; the load sensitivity
  // has to be beaten with paired repeats instead. "Time a block of K calls" does
  // NOT work either -- the interval between two calls contains the rest of the
  // step loop, not just the function body.
  struct timespec t0 {};
  static long long WallNs()
  {
    struct timespec ts {};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<long long>(ts.tv_sec) * 1000000000LL + ts.tv_nsec;
  }

  static unsigned long long Stride()
  {
    static const unsigned long long s = []() {
      const char* e = std::getenv("G4OPT_PROFILE_STRIDE");
      return e ? std::strtoull(e, nullptr, 10) : 1ull;
    }();
    return s ? s : 1ull;
  }

  static const char* Only()
  {
    static const char* o = std::getenv("G4OPT_PROFILE_ONLY");
    return o;
  }

  explicit ProcTimer(const char* n) : name(n)
  {
    if (ProfileProc()) {
      // Nested phases cannot be summed: each is sampled from an independent
      // subset and scaled by the stride, so their total can exceed wall time
      // (measured: 6217 ms attributed inside a 5020 ms run). Activating ONE
      // timer per run removes the nesting entirely, and then the total must be
      // <= wall time or the measurement is wrong.
      const char* only = Only();
      if (only != nullptr && std::string(only) != n) return;
      static unsigned long long tick = 0;
      const unsigned long long stride = Stride();
      if (++tick % stride == 0) {
        static const bool registered = []() {
          std::atexit(&ReportProcTable);
          return true;
        }();
        (void)registered;
        active = true;
        clock_gettime(CLOCK_MONOTONIC, &t0);
      }
    }
  }
  ~ProcTimer()
  {
    if (!active) return;
    const long long now = WallNs();
    const long long start = static_cast<long long>(t0.tv_sec) * 1000000000LL + t0.tv_nsec;
    AddProcTime(name, static_cast<unsigned long long>(now - start) * Stride());
  }
};

// G4OPT_ORACLE_NAV: G4Navigator::ComputeStep accepts the proposed step instead
// of doing a voxel search. Navigation becomes free; tracking survives.
inline bool NavFree()
{
  static const bool on = (std::getenv("G4OPT_ORACLE_NAV") != nullptr);
  return on;
}
}  // namespace G4Oracle

#endif
