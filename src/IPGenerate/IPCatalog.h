/*
Copyright 2022 The Foedag team

GPL License

Copyright (c) 2022 The Open-Source FPGA Foundation

This program is free software: you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation, either version 3 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License
along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */
#ifndef IPCATALOG_H
#define IPCATALOG_H

#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#if defined(_WIN32) || defined(__WIN32__) || defined(WIN32) || \
    defined(_MSC_VER) || defined(__CYGWIN__)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#ifndef __GNUC__
#include <direct.h>
#endif
#include <process.h>
#ifndef __SIZEOF_INT__
#define __SIZEOF_INT__ sizeof(int)
#endif
#else
#include <stdlib.h>
#include <sys/param.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>
#endif

namespace FOEDAG {

class Value {
 public:
  enum class Type { ConstInt, ParamInt, ParamString, ParamIpVal };
  Value() {}
  virtual ~Value() {}
  virtual uint32_t GetValue() const = 0;
  virtual const std::string GetSValue() const = 0;
  virtual const std::string& Name() const = 0;
  virtual Type GetType() const = 0;
};

class Constant : public Value {
 public:
  Constant(uint32_t value) : m_value(value) {}
  ~Constant() {}
  uint32_t GetValue() const { return m_value; }
  const std::string GetSValue() const { return std::to_string(m_value); }
  void SetValue(uint32_t value) { m_value = value; }
  const std::string& Name() const { return m_name; }
  Type GetType() const { return Type::ConstInt; }

 private:
  static std::string m_name;
  uint32_t m_value = 0;
};

class Parameter : public Value {
 public:
  Parameter(const std::string& name, uint32_t default_val)
      : m_name(name), m_default(default_val) {}
  ~Parameter() {}
  uint32_t GetValue() const { return (m_useDefault) ? m_default : m_value; }
  const std::string GetSValue() const { return std::to_string(m_value); }
  void SetValue(uint32_t value) {
    m_value = value;
    m_useDefault = false;
  }
  const std::string& Name() const { return m_name; }
  Type GetType() const { return Type::ParamInt; }

 private:
  std::string m_name;
  uint32_t m_default = 0;
  bool m_useDefault = true;
  uint32_t m_value = 0;
};

class SParameter : public Value {
 public:
  SParameter(const std::string& name, const std::string& default_val)
      : m_name(name), m_default(default_val) {}
  ~SParameter() {}
  uint32_t GetValue() const {
    return (m_useDefault) ? std::strtoull(m_default.c_str(), nullptr, 10)
                          : std::strtoull(m_value.c_str(), nullptr, 10);
  }
  const std::string GetSValue() const {
    return (m_useDefault) ? m_default : m_value;
  }
  void SetValue(const std::string& value) {
    m_value = value;
    m_useDefault = false;
  }
  const std::string& Name() const { return m_name; }
  Type GetType() const { return Type::ParamString; }

 private:
  std::string m_name;
  std::string m_default;
  bool m_useDefault = true;
  std::string m_value;
};

class Range {
 public:
  Range(Value* lrange, Value* rrange) : m_lrange(lrange), m_rrange(rrange) {}
  ~Range() {}
  const Value* LRange() const { return m_lrange; }
  const Value* RRange() const { return m_rrange; }

 private:
  Value* m_lrange = nullptr;
  Value* m_rrange = nullptr;
};

class Connector {
 public:
  enum class Type { Port, Interface };
  Connector() {}
  ~Connector() {}
  virtual Type GetType() const = 0;
};

class Port : public Connector {
 public:
  enum class Direction { Input, Output, Inout };
  enum class Function {
    Clock,
    AsyncSet,
    AsyncReset,
    SyncSet,
    SyncReset,
    Enable,
    Data
  };
  enum class Polarity { High, Low };

  Port(const std::string& name, Direction direction, Function function,
       Polarity polarity, Range& range)
      : m_name(name),
        m_direction(direction),
        m_function(function),
        m_polarity(polarity),
        m_range(range){};
  ~Port() {}
  Type GetType() const { return Type::Port; }
  const std::string& Name() const { return m_name; }
  Direction GetDirection() const { return m_direction; }
  Function GetFunction() const { return m_function; }
  Polarity GetPolarity() const { return m_polarity; }
  Range GetRange() const { return m_range; }

 private:
  std::string m_name;
  Direction m_direction;
  Function m_function;
  Polarity m_polarity;
  Range m_range;
};

class Interface : public Connector {
 public:
  Interface(const std::string& name, const std::vector<Connector*>& connections)
      : m_name(name), m_connections(connections) {}
  ~Interface() {}
  Type GetType() const { return Type::Interface; }
  const std::string& Name() const { return m_name; }
  const std::vector<Connector*>& Connections() const { return m_connections; }

 private:
  std::string m_name;
  std::vector<Connector*> m_connections;
};

class IPParameter : public Value {
 public:
  enum class ParamType { Int, Float, Bool, String, FilePath };
  IPParameter(const std::string& name, const std::string& display_name,
              const std::string& default_val, ParamType param_type)
      : m_name(name),
        m_title(display_name),
        m_default(default_val),
        m_paramType(param_type) {}
  ~IPParameter() {}
  const std::string GetSValue() const {
    return (m_useDefault) ? m_default : m_value;
  }
  void SetValue(const std::string& value) {
    m_value = value;
    m_useDefault = false;
  }
  void SetDependencies(const std::vector<std::string>& vals) {
    m_dependencies = vals;
  }
  const std::vector<std::string>& GetDependencies() const {
    return m_dependencies;
  }
  void SetDescription(const std::string& desc) { m_description = desc; }
  const std::string& GetDescription() { return m_description; }
  void SetOptions(const std::vector<std::string>& vals) { m_options = vals; }
  const std::vector<std::string>& GetOptions() const { return m_options; }
  void SetRange(const std::vector<std::string>& vals) { m_range = vals; }
  const std::vector<std::string>& GetRange() const { return m_range; }

  const std::string& Name() const { return m_name; }
  const std::string& GetTitle() const { return m_title; }
  Type GetType() const { return Type::ParamIpVal; }
  ParamType GetParamType() const { return m_paramType; }

  // Validates a candidate string value against this parameter's catalog
  // constraints (type, enum options, numeric range). Returns true if valid; on
  // failure returns false and sets `errorMsg` to a human-readable reason.
  // Mirrors the interactive validation the GUI performs via Qt validators /
  // comboboxes, so the non-GUI (batch / Tcl configure_ip) path enforces the
  // same rules.
  bool Validate(const std::string& value, std::string& errorMsg) const;

  // Returns true if this parameter is currently "active" (editable, and thus
  // should be validated). A parameter is inactive when it is statically
  // disabled (disable == "true") or when any boolean parameter it depends on
  // ("dependency" in the catalog) resolves to false. `paramValues` maps
  // parameter name -> current string value (supplied value or catalog default);
  // a dependency missing from the map is treated as false. Inactive fields keep
  // their default in the GUI and are never user-edited, so the batch path skips
  // validating them.
  bool IsActive(
      const std::map<std::string, std::string>& paramValues) const;

  // Human-readable type name: "int", "float", "bool", "string", "filepath".
  std::string ParamTypeStr() const;

  // Allowed-values description: "range: [min, max]" or "choices: a, b, c", or
  // "" when unconstrained. Mirrors the GUI's options-over-range precedence.
  std::string ConstraintStr() const;

  void SetDisable(const std::string& d) { m_disable = d; }
  std::string Disabled() const { return m_disable; }

 private:
  // This type supports multiple types other than uint32_t and therefore uses
  // strings at all times, this getter is made private to make it less accesible
  uint32_t GetValue() const { return (-1); }

  std::string m_name{};
  std::string m_title{};
  std::string m_description{};
  std::string m_default{};
  bool m_useDefault = true;
  std::string m_value{};
  ParamType m_paramType;
  std::vector<std::string> m_dependencies{};
  std::vector<std::string> m_options{};
  std::vector<std::string> m_range{};
  std::string m_disable{false};
};

// Returns a human-readable, one-parameter-per-line listing of the IP-value
// parameters in `params` (aligned name/type columns, plus each parameter's
// default and allowed values). Non-IP-value entries are skipped. Intended for
// CLI help/error output and reusable by future commands (e.g. listing the
// parameters of an IP).
std::string DescribeIPParameters(const std::vector<Value*>& params);

// Highest ip_manifest.json schema version this build understands. A manifest
// declaring a newer schema is still honoured: the known keys are read and the
// unknown ones ignored (forward compatible).
constexpr int kIPManifestSchema = 1;

// Availability metadata for a catalog IP, read from the optional
// "ip_manifest.json" that sits next to the IP's <name>_gen.py.
//
//   { "schema": 1, "maturity": "production|preview",
//     "maturity_note": "...", "requires": { "dsp_version": "2_0" } }
//
// THE FAIL-OPEN CONTRACT (canonical statement; other headers refer here).
//
// Three invariants govern every decision made from this struct:
//
//  1. Nothing is hidden without a stated reason. A missing, unreadable,
//     malformed or unrecognised manifest never removes an IP from the catalog
//     and never hides it from the listing.
//  2. Nothing that would build is rejected. Doubt about an IP produces a
//     warning and a build, not a refusal.
//  3. Fail-open must never erase a fabric requirement. (1) and (2) apply to
//     *visibility* and to *maturity*. They do not license pretending that an
//     unreadable manifest declared no fabric requirement: an IP whose
//     requirement cannot be read is reported as unverified, loudly, at every
//     surface - it is not silently reclassified as ungated. Instantiating a
//     DSPV2 IP on a DSPV1 fabric is a broken bitstream, not a warning.
//
// Concretely, that means every field below has a "no restriction" default, but
// requirementUnverifiable exists so that "we could not tell" is distinguishable
// from "there was nothing to tell", and manifestPresent so that "defaulted" is
// distinguishable from "the file says production".
struct IPAvailability {
  enum class Maturity { Production, Preview };
  // "maturity". Anything other than "production"/"preview" is treated as
  // production and reported through manifestWarning.
  Maturity maturity{Maturity::Production};
  // "maturity_note": free text shown with the preview warning.
  std::string maturityNote;
  // "requires.dsp_version": "<major>_<minor>" as produced by
  // QLDeviceManager::deviceDSPVersion(). Empty means "no fabric requirement" -
  // but only trust that when requirementUnverifiable is false.
  std::string requiredDspVersion;
  // True when an ip_manifest.json existed beside the generator. False means
  // every field here is a default, which is a robustness rule for third-party
  // and field installs rather than the shipping configuration - see invariant
  // 3 above and the reporting in `ip_catalog -all`.
  bool manifestPresent{false};
  // True when a manifest existed but its "requires" block could not be read as
  // written (unparsable file, wrong shape, wrong value type, unknown key).
  // The IP stays listed and buildable; the requirement is reported as
  // unchecked rather than assumed absent.
  bool requirementUnverifiable{false};
  // Everything that was wrong with the manifest, space separated. Non-empty
  // implies the manifest was present but not wholly usable as written.
  std::string manifestWarning;
};

class IPDefinition {
 public:
  // ProjectCopy stands in for an IP that is in no catalog any more but that
  // the project generated earlier (IPGenerator::FindGeneratedCopy). It has no
  // generator, parameters or connections and is never added to the catalog.
  // FilePath() is the copy's <vendor>/<library>/<name>/<version> directory
  // instead of a generator script: getIpInfoFromPath() takes the four names
  // from it, which makes GetBuildDir() and GetCachePath() of an instance
  // resolve to the copy.
  enum class IPType { LiteXGenerator, Other, ProjectCopy };
  IPDefinition(IPType type, const std::string& name,
               const std::string& build_name,
               const std::filesystem::path& filePath,
               const std::vector<Connector*>& connections,
               const std::vector<Value*>& parameters)
      : m_type(type),
        m_name(name),
        m_build_name(build_name),
        m_filePath(filePath),
        m_connections(connections),
        m_parameters(parameters){};
  void apply(IPType type, const std::string& name,
             const std::string& build_name,
             const std::filesystem::path& filePath,
             const std::vector<Connector*>& connections,
             const std::vector<Value*>& parameters) {
    m_type = type;
    m_name = name;
    m_build_name = build_name;
    m_filePath = filePath;
    m_connections = connections;
    m_parameters = parameters;
  }
  ~IPDefinition() {}
  IPType Type() const { return m_type; }
  const std::string& Name() const { return m_name; }
  const std::string& BuildName() const { return m_build_name; }
  const std::vector<Connector*>& Connections() const { return m_connections; }
  const std::filesystem::path FilePath() const { return m_filePath; }
  const std::vector<Value*> Parameters() const { return m_parameters; }
  bool Valid() const { return m_valid; }
  void Valid(bool valid) { m_valid = valid; }
  // Manifest-derived availability metadata. Set once by IPCatalogBuilder while
  // walking the catalog; survives the later re-apply() that fills in the
  // parameters, because apply() does not touch it.
  const IPAvailability& Availability() const { return m_availability; }
  void Availability(const IPAvailability& availability) {
    m_availability = availability;
  }

 private:
  IPType m_type;
  std::string m_name;
  std::string m_build_name;
  std::filesystem::path m_filePath;
  std::vector<Connector*> m_connections;
  std::vector<Value*> m_parameters;
  bool m_valid{true};
  IPAvailability m_availability{};
};

class IPInstance {
 public:
  IPInstance(const std::string& ipname, const std::string& version,
             IPDefinition* definition, std::vector<SParameter>& parameters,
             const std::string& moduleName,
             const std::filesystem::path& outputLocation)
      : m_ipname(ipname),
        m_version(version),
        m_definition(definition),
        m_parameters(parameters),
        m_moduleName(moduleName),
        m_outputLocation(outputLocation) {}
  ~IPInstance() {}
  const std::string& IPName() { return m_ipname; }
  const std::string& Version() { return m_version; }
  const IPDefinition* Definition() { return m_definition; }
  const std::vector<SParameter>& Parameters() { return m_parameters; }
  const std::string& ModuleName() { return m_moduleName; }
  const std::filesystem::path OutputLocation() { return m_outputLocation; }

  bool Generated() const { return m_generated; }
  void Generated(bool generated) { m_generated = generated; }

 private:
  std::string m_ipname;
  std::string m_version;
  IPDefinition* m_definition;
  std::vector<SParameter> m_parameters;
  std::string m_moduleName;
  std::filesystem::path m_outputLocation;
  bool m_generated{false};
};

class IPCatalog {
 public:
  IPCatalog() {}
  virtual ~IPCatalog() {}
  bool addIP(IPDefinition* def);
  const std::vector<IPDefinition*>& Definitions() { return m_definitions; }
  IPDefinition* Definition(const std::string& name);
  // Takes every definition whose generator lives under `root` (a catalog
  // root directory) out of the catalog and returns how many. The definitions
  // are retired, not deleted: IPInstance keeps raw pointers to them.
  size_t removeDefinitionsUnder(const std::filesystem::path& root);
  // True for a definition removeDefinitionsUnder took out of the catalog.
  bool isRetired(const IPDefinition* def) const;
  void WriteCatalog(std::ostream& out);
  static std::filesystem::path getPythonPath(const std::filesystem::path& envsPath);
#ifdef __APPLE__
  // On macOS getPythonPath() also covers the system Pythons: it is empty only
  // when none can run the generators, and this is the error text for that.
  static const std::string& noPythonMessage();
  // What a system Python needs to run the generators: no PYTHONHOME, and the
  // bundled litex packages when the install has them.
  static std::map<std::string, std::string> systemPythonEnvironment(
      const std::filesystem::path& envsPath);
#endif

 protected:
  std::vector<IPDefinition*> m_definitions;
  std::map<std::string, IPDefinition*> m_definitionMap;
  std::vector<IPDefinition*> m_retiredDefinitions;
};

struct VLNV {
  std::string vendor;
  std::string library;
  std::string name;
  std::string version;
};

struct IPDetails {
  std::string name;
  std::string version;
  std::string interface_str;
  std::string description;
};

VLNV getIpInfoFromPath(std::filesystem::path path);
IPDetails readIpDetails(const std::filesystem::path& path);

}  // namespace FOEDAG

#endif
