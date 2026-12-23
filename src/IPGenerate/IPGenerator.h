/*
Copyright 2021 The Foedag team

GPL License

Copyright (c) 2021 The Open-Source FPGA Foundation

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

#ifndef IPGENERATOR_H
#define IPGENERATOR_H

#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>
#include <map>
#include <memory>
#include <cassert>

#include "nlohmann_json/json.hpp"

#include "IPGenerate/IPCatalog.h"

namespace FOEDAG {

class TclInterpreter;
class Compiler;
class IPInstance;

class IPGenerator {
 public:
  // Availability of one catalog IP against a device.
  //
  // Every field is filled in for every IP. Because nothing may be hidden
  // without a stated reason, `reason` is never empty - not even for a plainly
  // available IP.
  struct IPStatus {
    bool available{true};   // may be configured
    bool listed{true};      // appears in the default `ip_catalog` listing
    bool preview{false};    // configure_ip warns about it, then proceeds
    bool unverified{false}; // fabric requirement could not be read; see below
    std::string state;      // "production" | "preview" | "unavailable"
    std::string reason;     // never empty; reads as a predicate on the IP name
  };

  // The device facts the availability rule needs. Hoisted into a value so a
  // listing evaluates one IP after another without re-reading and re-parsing
  // the device config.json once per IP.
  struct DeviceFacts {
    bool valid{false};       // a device is actually selected
    std::string name;        // device_variant.devicename
    std::string dspVersion;  // QLDeviceManager::deviceDSPVersion()
  };
  // Reads the device currently selected in QLDeviceManager. When no device is
  // selected the version field is left empty rather than defaulted, so the
  // "1_0" fallback for devices without a DSP_TYPE can never stand in for a
  // device that is not there.
  static DeviceFacts CurrentDeviceFacts();

  // Single source of truth for whether a catalog IP can be used, shared by the
  // ip_catalog listing, the ip_catalog <name> query and configure_ip so the
  // three surfaces cannot drift.
  //
  // Gating is entirely data driven: it comes from the IP's optional
  // ip_manifest.json, never from the IP's name. See the fail-open contract on
  // IPAvailability (IPCatalog.h) for the rules this implements - in
  // particular, an IP whose requirement could not be read comes back
  // available and listed but with `unverified` set, not silently ungated.
  // `catalog` is consulted only to check that a suggested alternative exists.
  static IPStatus EvaluateAvailability(const IPDefinition* def,
                                       IPCatalog* catalog,
                                       const DeviceFacts& device);
  // As above, against the device currently selected. Convenience for the
  // single-IP callers; a loop should hoist CurrentDeviceFacts() instead.
  static IPStatus EvaluateAvailability(const IPDefinition* def,
                                       IPCatalog* catalog);

  // Warning text for a preview IP, shared by the console, the flow log and the
  // comment stamped into the generated wrapper so the three cannot drift.
  static std::string PreviewNotice(const IPDefinition* def);
  // Warning text for an IP whose fabric requirement could not be read.
  static std::string UnverifiedRequirementNotice(const IPDefinition* def);

  // Prepends `line` as a comment to a generated wrapper source, looked up as
  // <srcDir>/<baseName>.v and .sv. Returns false when nothing matched; the
  // generators name the file "<module>_<version>", and getting that wrong made
  // this an undetectable no-op, so the miss is now both returned and warned
  // about. Public so a test can exercise it against a real file.
  static bool StampWrapperComment(Compiler* compiler,
                                  const std::filesystem::path& srcDir,
                                  const std::string& baseName,
                                  const std::string& line);

  // True when `copy`, the build directory of an instance
  // (<vendor>/<library>/<name>/<version>/<moduleName>/, what GetBuildDir()
  // returns), holds what ipgenerate wrote for this request: the cache file
  // <ipName>_<moduleName>.json is there and records exactly the -P set in
  // `parameters` (names and values as given; defaults are not filled in)
  // and, when the file and `targetDevice` both name a device, the same
  // device. This is the whole reuse test of ipgenerate. No catalog is looked
  // at, so that updating or reinstalling a catalog does not replace what a
  // project was built with; delete_ip, then configure_ip and ipgenerate,
  // takes the catalog's IP again.
  // Without a cache file the result is false and `whyNot` is left alone.
  // With one that cannot be read, or that records other parameters or
  // another device, the result is false and `whyNot` gets one sentence that
  // says which; it is worded for configure_ip's fallback, the only caller
  // that reports it. Only reads the file system, so a test can run it on a
  // temporary tree.
  static bool GeneratedCopyMatches(const std::filesystem::path& copy,
                                   const std::string& ipName,
                                   const std::string& moduleName,
                                   const std::vector<SParameter>& parameters,
                                   const std::string& targetDevice,
                                   std::string* whyNot = nullptr);

  // For an IP that is in no catalog, so that no definition tells its vendor,
  // library and version: looks under `ipsRoot` for a copy of `ipName` and
  // module `moduleName` that GeneratedCopyMatches() accepts and that has a
  // non-empty src/. Returns the <vendor>/<library>/<name>/<version>
  // directory above that copy, which is what a stand-in definition is built
  // on (IPDefinition::IPType::ProjectCopy), or an empty path. `whyNot` is
  // set as by GeneratedCopyMatches(), and also when the copy has no sources.
  static std::filesystem::path FindGeneratedCopy(
      const std::filesystem::path& ipsRoot, const std::string& ipName,
      const std::string& moduleName, const std::vector<SParameter>& parameters,
      const std::string& targetDevice, std::string* whyNot = nullptr);

  // What a generated copy is tied to besides its parameters:
  // <family>/<foundry>/<node>/<device> of the target device in lower case,
  // empty when none is selected. Recorded in the cache file of every copy.
  // Layout and corner are left out: the IP catalogs are per device, not per
  // layout or corner.
  std::string TargetDeviceKey() const;

  IPGenerator(const std::filesystem::path& installDir, IPCatalog* catalog, Compiler* compiler);
  virtual ~IPGenerator() {}

  void setIpOutputLocation(const std::string& moduleName, const std::string& version, const std::filesystem::path& ipOutputLocation);
  void shareContext();
#ifdef __APPLE__
  // Fits environment() to the system python3 when no bundled Python can run.
  void setupPythonFallback();
#endif
  const std::map<std::string, std::string>& environment() const { return m_environment; }
  
  std::filesystem::path EnvsPath() const;
  std::filesystem::path IPCatalogPath() const;
  // The installed catalog root the tool ships (dev/IP_Catalog in the aurora
  // layout) — the one definition of that path, shared by the Tcl lazy load
  // and the GUI catalog tree.
  std::filesystem::path DefaultIPCatalogPath() const;
  // The project-local user catalog (<project>/IP_Catalog), searched in
  // addition to the installed one. Empty when no project is open. An
  // -rpm_ip authoring project packages its IP here by default.
  std::filesystem::path ProjectUserCatalogPath() const;
  // The selected device's own catalog (<device dir>/aurora/IP_Catalog) —
  // device-specific IPs that ship with the device data. Empty when no valid
  // device target is selected.
  std::filesystem::path DeviceCatalogPath() const;
  // Lazily load the catalog roots the tool knows about (installed, then
  // device-local, then project-local; a name found in two roots is a load
  // error), each at most once per session — BuildLiteXIPCatalog records the
  // scanned roots and only this loader consults the record. Called by
  // ip_catalog/configure_ip; explicit add_litex_ip_catalog calls always
  // rescan and never suppress these defaults. A device-target change is
  // handled by SyncDeviceCatalog() first.
  void LoadDefaultCatalogs();
  // Keeps the catalog's device IPs those of the current target device: when
  // the device catalog root differs from the one whose IPs are loaded, the
  // previous device's IPs are taken out of the catalog and its root is
  // forgotten, so that the new device's catalog (often the same IP names,
  // built for another device) loads instead of being refused as duplicates.
  void SyncDeviceCatalog();

  IPCatalog* Catalog() { return m_catalog; }
  Compiler* GetCompiler() { return m_compiler; }
  bool RegisterCommands(TclInterpreter* interp, bool batchMode);
  std::vector<IPInstance*> IPInstances() { return m_instances; }
  // A preview (configure_ip -template) is kept apart from the instances, so it
  // never replaces or adds to them.
  bool AddIPInstance(IPInstance* instance, bool preview = false);
  IPInstance* PreviewInstance() { return m_preview.get(); }
  IPInstance* GetIPInstance(const std::string& moduleName);
  FOEDAG::Value* GetCatalogParam(IPInstance* instance,
                                 const std::string& paramName);
  void RemoveIPInstance(IPInstance* instance);
  void RemoveIPInstance(const std::string& moduleName);
  void DeleteIPInstance(IPInstance* instance);
  void DeleteIPInstance(const std::string& moduleName);
  void ResetIPList() {
    m_instances.erase(m_instances.begin(), m_instances.end());
  }
  bool Generate();
  std::pair<bool, std::string> IsSimulateIpSupported(
      const std::string& name) const;
  void SimulateIp(const std::string& name);
  std::pair<bool, std::string> OpenWaveForm(const std::string& name);
  std::filesystem::path GetBuildDir(IPInstance* instance) const;
  std::filesystem::path GetSimDir(IPInstance* instance) const;
  std::filesystem::path GetSimArtifactsDir(IPInstance* instance) const;
  std::filesystem::path GetCachePath(IPInstance* instance) const;
  std::filesystem::path GetTmpCachePath(IPInstance* instance) const;
  std::filesystem::path GetTmpPath() const;
  std::filesystem::path GetProjectIPsPath(const std::string& moduleName, const std::string& version) const;
  std::filesystem::path GetProjectIPsPath() const;
  std::filesystem::path GetMetaPath(const std::filesystem::path& base,
                                    IPInstance* inst) const;
  std::vector<std::filesystem::path> GetDesignFiles(IPInstance* instance);
  std::vector<std::filesystem::path> GetDesignAndCacheFiles(
      IPInstance* instance);
  std::vector<std::filesystem::path> GetCacheFiles(IPInstance* instance);

 protected:
  std::pair<bool, std::string> SimulateIpTcl(const std::string& name);

 protected:
  IPCatalog* m_catalog = nullptr;
  Compiler* m_compiler = nullptr;
  std::vector<IPInstance*> m_instances;
  std::unique_ptr<IPInstance> m_preview;
  std::map<std::string, std::string> m_environment;

private:
  std::filesystem::path m_installDir;
  std::map<std::string, std::filesystem::path> m_ipOutputLocations;
  // Device catalog root (weakly canonical) whose IPs are in the catalog;
  // empty when none. Maintained by SyncDeviceCatalog().
  std::filesystem::path m_deviceCatalogRoot;
  // Stand-in definitions (IPType::ProjectCopy) that configure_ip created for
  // IPs found only in the project. Instances point at them.
  std::vector<std::unique_ptr<IPDefinition>> m_projectCopyDefinitions;

  void dumpDeviceInfo(const std::filesystem::path&);
  void dumpParameterModifications(const std::filesystem::path&);
  void saveJsonFile(const nlohmann::json& data, const std::filesystem::path& filepath);
};

}  // namespace FOEDAG

#endif
