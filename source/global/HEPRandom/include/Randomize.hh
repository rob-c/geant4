//
// ********************************************************************
// * License and Disclaimer                                           *
// *                                                                  *
// * The  Geant4 software  is  copyright of the Copyright Holders  of *
// * the Geant4 Collaboration.  It is provided  under  the terms  and *
// * conditions of the Geant4 Software License,  included in the file *
// * LICENSE and available at  http://cern.ch/geant4/license .  These *
// * include a list of copyright holders.                             *
// *                                                                  *
// * Neither the authors of this software system, nor their employing *
// * institutes,nor the agencies providing financial support for this *
// * work  make  any representation or  warranty, express or implied, *
// * regarding  this  software system or assume any liability for its *
// * use.  Please see the license in the file  LICENSE  and URL above *
// * for the full disclaimer and the limitation of liability.         *
// *                                                                  *
// * This  code  implementation is the result of  the  scientific and *
// * technical work of the GEANT4 collaboration.                      *
// * By using,  copying,  modifying or  distributing the software (or *
// * any work based  on the software)  you  agree  to acknowledge its *
// * use  in  resulting  scientific  publications,  and indicate your *
// * acceptance of all terms of the Geant4 Software license.          *
// ********************************************************************
//
//
//
#ifndef randomize_h
#define randomize_h 1

#include <CLHEP/Random/Randomize.h>

// Distributions used ...
//
#include <CLHEP/Random/RandBit.h>
#include <CLHEP/Random/RandExponential.h>
#include <CLHEP/Random/RandFlat.h>
#include <CLHEP/Random/RandGamma.h>
#include <CLHEP/Random/RandGaussQ.h>
#include <CLHEP/Random/RandGeneral.h>
#include <CLHEP/Random/RandPoissonQ.h>
#include <cstdlib>

#define G4RandStat CLHEP::HepStat
#define G4RandFlat CLHEP::RandFlat
#define G4RandBit CLHEP::RandBit
#define G4RandGamma CLHEP::RandGamma
#define G4RandGauss CLHEP::RandGaussQ
#define G4RandExponential CLHEP::RandExponential
#define G4RandGeneral CLHEP::RandGeneral

// --- cached uniform random source ------------------------------------------
//
// G4UniformRand() is called in the innermost loop of tracking, and the obvious
// spelling of it costs a lot more than a uniform deviate:
//
//     CLHEP::HepRandom::getTheEngine()->flat()
//
// getTheEngine() is an out-of-line function in the CLHEP library that forwards
// to theDefaults(), which resolves a function-local thread_local (a TLV lookup)
// and then hands back a shared_ptr-held raw pointer. Profiling this build put
// ~9% of self time in getTheEngine() + theDefaults() and a further ~4% in
// _tlv_get_addr. None of that is physics.
//
// Caching the pointer per thread removes the cross-library call and the guard
// on every draw, while leaving the sequence of values *bit for bit identical*:
// this only changes how the engine is reached, never what it produces. That is
// what makes it safe to compare against a reference digest.
//
// A C++17 inline variable has exactly one instance across the whole program, so
// every Geant4 library shares one cache and G4InvalidateRandomEngineCache()
// reaches all of them. If an engine is swapped mid-run
// (CLHEP::HepRandom::setTheEngine), call that or the cache goes stale.
//
// The TLS model is not adjustable here. Geant4 builds its own libraries with
// GEANT4_BUILD_TLS_MODEL=initial-exec (the default), but on Darwin that is a
// no-op: Apple clang ignores __attribute__((tls_model("initial-exec"))) on
// Mach-O and always emits a .tbss descriptor reached through __tlv_bootstrap.
// That was verified by compiling this accessor with and without the attribute
// and diffing the assembly -- byte-identical, both still __tlv_bootstrap. So the
// ~4.7% of samples sitting in _tlv_get_addr cannot be removed this way, and the
// attribute is deliberately absent rather than forgotten.
namespace G4RandomDetail
{
inline thread_local CLHEP::HepRandomEngine* theCachedEngine = nullptr;

inline void InvalidateEngineCache()
{
  theCachedEngine = nullptr;
}

// --- ceiling oracles ------------------------------------------------------
//
// These make one cost centre deliberately free so its maximum possible worth
// can be MEASURED rather than argued from a profile's sample shares. They are
// enabled by environment variable, are off by default, and are NOT physics
// preserving: the values they return are cheap stand-ins. Use them only to
// bound what a subsystem could ever be worth, never for a speedup claim.
//
//   G4OPT_ORACLE_RNG=1   replace every uniform draw with a 2-instruction PRNG
//
// The difference in retired instructions per event between a normal run and an
// oracle run is the total cost of that subsystem including its access path, so
// 1/(1 - share) is the ceiling on any optimisation of it.
inline bool OracleEnabled(const char* name)
{
  static const bool on = (std::getenv(name) != nullptr);
  return on;
}

inline double OracleUniform()
{
  static thread_local unsigned long long s = 0x9E3779B97F4A7C15ull;
  s ^= s << 13;
  s ^= s >> 7;
  s ^= s << 17;
  return static_cast<double>(s >> 11) * 0x1.0p-53;
}

inline CLHEP::HepRandomEngine* Engine()
{
  CLHEP::HepRandomEngine* engine = theCachedEngine;
  if(engine == nullptr)
  {
    engine = CLHEP::HepRandom::getTheEngine();
    theCachedEngine = engine;
  }
  return engine;
}

// G4Random is CLHEP::HepRandom except that reaching for the engine goes through
// the cache above. That distinction matters because `G4Random::getTheEngine()`
// is the spelling the physics models actually use -- Grep finds it in
// G4ModifiedTsai, G4KleinNishinaCompton, G4UniversalFluctuation and others --
// and while G4Random was a plain #define to CLHEP::HepRandom, every one of
// those calls took the uncached out-of-line route. After the first version of
// this patch the profile still showed 2.5% in getTheEngine()+theDefaults()
// coming purely from those direct callers, because only G4UniformRand() had
// been routed through the cache.
//
// Deriving leaves everything else alone: HepRandom's other members are static,
// so G4Random::setTheSeed(), G4Random::showEngineStatus(),
// G4Random::getTheGenerator() and the rest are inherited and resolve to CLHEP
// exactly as before. Only getTheEngine() is shadowed, and setTheEngine() with
// it so that swapping the engine through this spelling cannot leave the cache
// stale.
struct RandomAccess : CLHEP::HepRandom
{
  static CLHEP::HepRandomEngine* getTheEngine() { return Engine(); }

  static void setTheEngine(CLHEP::HepRandomEngine* newEngine)
  {
    CLHEP::HepRandom::setTheEngine(newEngine);
    InvalidateEngineCache();
  }
};

inline double Uniform()
{
  if (OracleEnabled("G4OPT_ORACLE_RNG")) {
    return OracleUniform();
  }
  return Engine()->flat();
}
}  // namespace G4RandomDetail

#define G4Random G4RandomDetail::RandomAccess


#define G4UniformRand() (G4RandomDetail::Uniform())


#endif  // randomize_h
