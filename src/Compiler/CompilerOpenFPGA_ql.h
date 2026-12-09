/*
Copyright 2022 The Foedag team

GPL License

Copyright (c) 2021-2022 The Open-Source FPGA Foundation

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

// clang-format off

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <mutex>
#include <optional>
#include <string>
#include <vector>
#include <QString>

#include "Compiler/BlifParser.h"
#include "Compiler/Compiler.h"
#include "Compiler/CommandWrapper.h"
#include "Compiler/TaskCompilationStateManager.h"
#include "Compiler/EngineBackend.h"
#include "Compiler/PackLayout.h"
#include "Compiler/EngineStatusRefresh.h"
#include "QLDeviceManager.h"
#include "QLMetricsManager.h"

#ifndef COMPILER_OPENFPGA_QL_H
#define COMPILER_OPENFPGA_QL_H

struct VprStageCfg {
  bool use_place_file = true;
  bool use_route_file = true;
};

namespace FOEDAG {
#if UPSTREAM_UNUSED
//enum class SynthesisType { Yosys, QL, RS };
#endif // #if UPSTREAM_UNUSED

class CompilerOpenFPGA_ql : public Compiler {
    friend class QLSettingsManager;
    friend class QLMetricsManager;
    friend class QLDeviceManager;
 public:
  CompilerOpenFPGA_ql();
#if UPSTREAM_UNUSED
  ~CompilerOpenFPGA_ql() = default;
#endif // #if UPSTREAM_UNUSED
  ~CompilerOpenFPGA_ql();

  void AnalyzeExecPath(const std::filesystem::path& path) {
    m_analyzeExecutablePath = path;
  }
  void YosysExecPath(const std::filesystem::path& path) {
    m_yosysExecutablePath = path;
  }
  void OpenFpgaExecPath(const std::filesystem::path& path) {
    m_openFpgaExecutablePath = path;
  }
  void VprExecPath(const std::filesystem::path& path) {
    m_vprExecutablePath = path;
  }
  void StaExecPath(const std::filesystem::path& path) {
    m_staExecutablePath = path;
  }
  void PinConvExecPath(const std::filesystem::path& path) {
    m_pinConvExecutablePath = path;
  }
  void ArchitectureFile(const std::filesystem::path& path) {
    m_architectureFile = path;
  }

  std::filesystem::path getPostSynthVerilogFilePath() const;
  std::filesystem::path getPostSynthNetFilePath() const;
  std::filesystem::path getPostSynthBlifFilePath() const;
  std::filesystem::path getDesignSourceNetlistPath() const;

  void setCustomYosysScript(const std::string& script) { m_customYosysScript = script; }
  void OpenFpgaArchitectureFile(const std::filesystem::path& path) {
    m_OpenFpgaArchitectureFile = path;
  }
  void OpenFpgaSimSettingFile(const std::filesystem::path& path) {
    m_OpenFpgaSimSettingFile = path;
  }
  void OpenFpgaBitstreamSettingFile(const std::filesystem::path& path) {
    m_OpenFpgaBitstreamSettingFile = path;
  }
  void OpenFpgaRepackConstraintsFile(const std::filesystem::path& path) {
    m_OpenFpgaRepackConstraintsFile = path;
  }
  void OpenFpgaFabricKeyFile(const std::filesystem::path& path) {
    m_OpenFpgaFabricKeyFile = path;
  }
  void OpenFpgaPinmapXMLFile(const std::filesystem::path& path) {
    m_OpenFpgaPinMapXml = path;
  }
  void PbPinFixup(const std::string& name) { m_pb_pin_fixup = name; }
  void DeviceSize(const std::string& XxY) { m_deviceSize = XxY; }
  void Help(std::ostream* out);
  void Version(std::ostream* out);
  void KeepAllSignals(bool on) { m_keepAllSignals = on; }
  const std::string& YosysPluginLibName() { return m_yosysPluginLib; }
  const std::string& YosysPluginName() { return m_yosysPlugin; }
  const std::string& YosysMapTechnology() { return m_mapToTechnology; }

  void YosysPluginLibName(const std::string& libname) {
    m_yosysPluginLib = libname;
  }
  void YosysPluginName(const std::string& name) { m_yosysPlugin = name; }
  void YosysMapTechnology(const std::string& tech) { m_mapToTechnology = tech; }

  const std::string& PerDeviceSynthOptions() { return m_perDeviceSynthOptions; }
  void PerDeviceSynthOptions(const std::string& options) {
    m_perDeviceSynthOptions = options;
  }

#if UPSTREAM_UNUSED
  void SynthType(SynthesisType type) { m_synthType = type; }
#endif // #if UPSTREAM_UNUSED
  
  const std::string& PerDevicePnROptions() { return m_perDevicePnROptions; }
  void PerDevicePnROptions(const std::string& options) {
    m_perDevicePnROptions = options;
  }

  std::pair<std::filesystem::path, std::string> findCurrentDevicePinTableCsv() const;

  std::filesystem::path GenerateTempFilePath(bool managedOutside = false);
  int CleanTempFiles();
  void CleanScripts();

  /// Decrypt a device `.en` file to disk using the `<family>_Supp.db` key
  /// database located in `deviceTypeDir`. On success writes `dst_plain` and
  /// returns true. On failure logs via ErrorMessage() and returns false.
  bool decryptDeviceFile(const std::filesystem::path& src_en,
                         const std::filesystem::path& dst_plain,
                         const std::filesystem::path& deviceTypeDir,
                         const std::string& deviceTypeString);

  /// Decrypt a device `.en` file into `out_plaintext` instead of to disk, using
  /// the same key database as decryptDeviceFile(). For data this process parses
  /// itself: staging a ~12MB architecture in /tmp to read it back costs the
  /// write, leaves the plaintext world-readable, and strands the file if the run
  /// is killed. Files handed to vpr/openfpga still need decryptDeviceFile(),
  /// because those are separate processes that take a path.
  /// On failure logs via ErrorMessage() and returns false; `out_plaintext` is
  /// then unspecified.
  bool decryptDeviceFileToString(const std::filesystem::path& src_en,
                                 const std::filesystem::path& deviceTypeDir,
                                 const std::string& deviceTypeString,
                                 std::string& out_plaintext);

  /// Encrypt each file in `paths` in place (produces `<path>.en`) using a
  /// key DB at `<deviceTypeDir>/<deviceTypeString>_Supp.db`. If the key DB
  /// does not exist, one is generated and saved to that path.
  bool encryptDeviceFiles(const std::vector<std::filesystem::path>& paths,
                          const std::filesystem::path& deviceTypeDir,
                          const std::string& deviceTypeString);

  /// Encrypt `src_plain` to `dst_en` with an existing key database, so a private
  /// file outlives this process. Removes `dst_en` on failure.
  static bool storeEncryptedCopy(const std::filesystem::path& src_plain,
                                 const std::filesystem::path& dst_en,
                                 const std::filesystem::path& cryptdb);
  /// Decrypt a storeEncryptedCopy() file to the private `dst_plain` (owner-only).
  /// Removes `dst_plain` on failure.
  static bool restoreEncryptedCopy(const std::filesystem::path& src_en,
                                   const std::filesystem::path& dst_plain,
                                   const std::filesystem::path& cryptdb);
  /// The current device's `<family>_Supp.db`.
  std::filesystem::path deviceKeyDb();

  /// The per-region clock binding of a device with clock regions (aurora2
  /// docs/specs/per-region-clock-binding): the repack design constraints and the clock
  /// selectors' mode bits of one placement. The bitstream stage computes them with the
  /// clock-region driver's binding step (`clock-region-place bind`) from the packed
  /// netlist, the place file, the clock pads, the region file and the record
  /// clock-aware placement left of that placement; nothing of the binding is kept
  /// between stages.
  struct ClockBindingJob {
    std::filesystem::path workdir;     ///< the project's clock-regions directory
    std::filesystem::path netFile;
    std::filesystem::path placeFile;
    std::filesystem::path clockPads;
    std::filesystem::path regionFile;  ///< as installed, plaintext or `.en`
    bool regionEncrypted = false;
    /// The two files to write: in `workdir`, or private to this process when the
    /// region file is encrypted.
    std::filesystem::path repack;
    std::filesystem::path selectorBits;
  };
  struct ClockBindingPlan {
    std::optional<ClockBindingJob> job;  ///< none on a device without clock regions
    std::string error;                   ///< why the stage cannot run; empty otherwise
  };
  /// The binding the bitstream stage computes, from the lookup of the device's region
  /// file (`regionFile`, `regionError`: QLDeviceManager::deviceClockRegionFile). A
  /// device that names a region file the lookup cannot resolve is an error, never a
  /// device without regions: its bitstream would not carry the placement's binding.
  /// The job's two files go to the project's clock-regions directory, or, with an
  /// encrypted region file, to two names `privateFile` gives (empty when it cannot).
  /// The netlist and the place file are the caller's, from its VPR command.
  static ClockBindingPlan clockBindingPlan(const std::filesystem::path& projectPath,
                                           const std::string& projectName,
                                           const std::filesystem::path& regionFile,
                                           const std::string& regionError, bool regionEncrypted,
                                           const std::function<std::filesystem::path()>& privateFile);
  /// True when the record clock-aware placement left in `job.workdir` is one the binding
  /// step accepts for the files of `job`: complete, and made from these very files (their
  /// SHA-256; the region file as installed). Placement is skipped only then, so it never
  /// stays skipped while Bitstream says to run it again.
  static bool clockBindingRecordMatches(const ClockBindingJob& job);
  /// The binding step's command line; `regionPlain` is the region file as the driver
  /// reads it, the decrypted copy of an encrypted one; `--regions-installed` names the
  /// file as installed, by which the record knows it.
  static std::vector<std::string> clockBindingCommand(const std::filesystem::path& driver,
                                                      const ClockBindingJob& job,
                                                      const std::filesystem::path& regionPlain);
  struct ClockBindingOutcome {
    bool bound = false;
    std::string reason;  ///< why not, when not bound
  };
  /// What `<driver> bind --help` tells of the installed clock-region driver: it has
  /// the binding step (exit 0); it is older than the step (exit 2, argparse's
  /// "invalid choice: 'bind'"); or it cannot be run at all (anything else).
  struct ClockDriverProbe {
    enum Verdict { Binds, NoBindStep, CannotRun };
    Verdict verdict = CannotRun;
    int status = -1;        ///< the probe's exit status; negative when it did not end
    std::string firstLine;  ///< the first line it wrote to stderr, or why it did not start
  };
  static ClockDriverProbe probeClockRegionDriver(const std::filesystem::path& driver);
  /// The reason to give when `driver` ended with `exitStatus` and left no verdict:
  /// `plain` when it was stopped or crashed (a negative status) or has the binding step;
  /// otherwise what `probe` found, a driver older than the step or one that cannot run.
  static std::string clockDriverNoVerdict(const std::string& driver, int exitStatus,
                                          const std::string& plain,
                                          const std::function<ClockDriverProbe()>& probe);
  /// The verdict of a binding step, from its exit status and its result file; without a
  /// verdict in the file, clockDriverNoVerdict() with `probe`.
  static ClockBindingOutcome clockBindingOutcome(const std::filesystem::path& resultFile,
                                                 int exitStatus, const std::string& driver,
                                                 const std::function<ClockDriverProbe()>& probe);
  /// What to tell the user when the installed driver is older than the binding step.
  static std::string clockBindingStepMissing(const std::string& driver);
  /// True when floorplanning writes this device's repack constraints privately (an
  /// encrypted template, no clock regions) and this process has not run it yet.
  bool privateRepackMissing();
  /// The project whose floorplanning this process last ran with private repack output.
  std::string m_privateRepackGeneratedIn;
  std::mutex m_privateRepackMutex;

  // The "longest DSP chain" lines of a synthesis log: how many, and the length on the last.
  struct LongestDspChain {
    int line_count = 0;
    std::optional<int> length;
  };
  static LongestDspChain findLongestDspChain(std::istream& synth_log);
  static bool scriptHasMaxChainLengthOption(std::istream& add_layout_script);
  static bool deviceHasDspV4(const json& device_config);
  // What packing prints about the longest DSP chain, and what it adds to the add_layout.py command.
  struct MaxChainLengthDecision {
    std::string repeated_lines_message;
    std::string message;
    bool message_is_warning = false;
    std::string option;
  };
  static MaxChainLengthDecision decideMaxChainLength(const LongestDspChain& longest_chain,
                                                     bool device_has_dsp_v4,
                                                     bool auto_layout_mode,
                                                     bool script_has_option,
                                                     const std::string& synth_log_name);

  // True for a device file that Verific reads as a library, so a design can instantiate its cells.
  static bool isVerificLibraryFile(const std::string& filename);

  std::string ToUpper(std::string str);
  std::string ToLower(std::string str);
  
  std::filesystem::path configurePowerCalculatorInput(QLDeviceTarget);
#ifdef LEGACY_POWER_CALCULATOR
  long double PowerEstimator_Dynamic();
  long double PowerEstimator_Leakage();
#endif // LEGACY_POWER_CALCULATOR

  virtual std::tuple<std::string, std::string> BaseVprCommandLEGACY(QLDeviceTarget device_target = QLDeviceTarget());
  CommandWrapperPtr BaseVprCommand(QLDeviceTarget device_target = QLDeviceTarget(), const VprStageCfg& cfg = VprStageCfg());
  // Appends the pnr_options to a finished VPR command. VPR rejects an option
  // given twice, so an option the command already has is replaced, with a warning.
  void applyPnrOptions(CommandWrapper& command);
  void applyPnrOptions(std::string& command, bool warn = true);

  // CRR rr_graph origin offsets for this device, one "--flag value" per entry,
  // empty when none are needed. An offset already present in 'existing_options'
  // (the vpr options so far) is kept, with a warning if it disagrees.
  std::vector<std::string> rrGraphOffsetOptions(QLDeviceTarget device_target,
                                                const std::string& existing_options);

  std::string staProfile(const QLDeviceTarget& device) const;  
  bool collectStaDevices(std::map<std::string, QLDeviceTarget>& devices) const;
  QLDeviceTarget getDeviceByStaProfile(const std::string staProfile) const;
  std::string uniqueStaVprOptions() const;
  
  void onQdcFileSaved();
  void onPcfFileSaved();

 public:
  // [aurora2#1725] The Floor Planning panel asks for its reports: they run with every compile
  // while it is open, and on opening it writes whichever is missing.
  void setFloorplanningPanelOpen(bool open) { m_floorplanningPanelOpen = open; }
  void RefreshFloorplanningReports();
  // [aurora2#3068] The panel asks for one floorplanning synthesis, so it can open before the
  // .qdc has a set_region. The request ends with the next synthesis task.
  void requestOwnerTable() { m_ownerTableRequested = true; m_standardSynthesisRequested = false; }
  // The legacy panel needs atom names from standard synthesis, even when the .qdc is v2.
  void requestStandardSynthesis() { m_standardSynthesisRequested = true; m_ownerTableRequested = false; }
  // [aurora2#3068] Why the panel has, or lacks, the owner table it needs.
  enum class OwnerTableState {
    Written,            // the last synthesis wrote it
    Unsupported,        // this synthesis cannot write one (older plugin, no -blif)
    SynthesisOutdated,  // the .qdc has a set_region, but synthesis ran before it
    NoRegion            // the .qdc has no set_region, so synthesis was legacy
  };
  OwnerTableState ownerTableState();

  /// Register an annotated relative-placement IP netlist (via the
  /// `ip_add_to_design` Tcl command, either as an explicit .eblif/.blif path
  /// or auto-discovered from a catalog IP instance's rel_macro/ dir).
  /// Duplicates are ignored. Registrations are per project — see
  /// PruneRelIpBlifs(). See docs/development/relative_macro_placement/ in
  /// aurora2.
  ///
  /// `stub` is the IP's generated blackbox stub source (catalog IPs only;
  /// empty for the direct-netlist form, which carries no stub). It is only
  /// consumed by the Synplify synthesis flow, whose yosys pass reads the
  /// Synplify netlist instead of the design sources and therefore must read
  /// the stub explicitly. m_relIpStubs stays index-aligned with
  /// m_relIpBlifs.
  void AddRelIpBlif(const std::filesystem::path& path,
                    const std::filesystem::path& stub = {}) {
    PruneRelIpBlifs();
    if (std::find(m_relIpBlifs.begin(), m_relIpBlifs.end(), path) ==
        m_relIpBlifs.end()) {
      m_relIpBlifs.push_back(path);
      m_relIpStubs.push_back(stub);
    }
  }
  const std::vector<std::filesystem::path>& RelIpBlifs() const {
    return m_relIpBlifs;
  }
  const std::vector<std::filesystem::path>& RelIpStubs() const {
    return m_relIpStubs;
  }
  /// Registered netlists belong to the project they were registered under;
  /// clear them when the session's project changed since. Called on
  /// registration and by every consumer of m_relIpBlifs, so netlists cannot
  /// leak into another project's synthesis through ANY project-switch path —
  /// GUI open_project in particular never passes through CreateDesign.
  void PruneRelIpBlifs();

  /// Records an explicit `verific_parser on|off` from the Tcl script. For the
  /// rest of the session that request takes priority over
  /// `general > options > verific` in the settings JSON; see ResolveUseVerific().
  void SetUseVerificFromTcl(bool on);

 protected:
  /// Refuses, without starting it, a command that would have VPR write data built
  /// from the decrypted architecture of an encrypted device (REQ-131 of aurora2's
  /// docs/specs/aurora-flow-engine); see RefuseDumpingCommand().
  int ExecuteAndMonitorSystemCommand(const std::string& command,
                                     const std::string logFile = std::string{},
                                     bool appendLog = false) override;
  /// True, after reporting the options, when `command` would dump on an
  /// encrypted device; see findRefusedDumpOptions().
  bool RefuseDumpingCommand(const std::string& command);
  /// True when VPR reads an encrypted architecture: the device's installed one,
  /// or the one pack generates in AUTO/CUSTOM layout mode, always saved as .en.
  virtual bool DeviceIsEncrypted();
  /// The current device's VPR architecture as QLDeviceManager finds it; empty when
  /// there is none.
  virtual std::filesystem::path InstalledVPRArchitectureFile();
  virtual bool IPGenerate();
  virtual bool Analyze();
  virtual bool Synthesize();
  virtual bool Packing();
  void reportPackOverflows();
  void reportUnplacedBlocks();
  virtual bool GlobalPlacement();
  virtual bool Placement();
  virtual bool ConvertSdcPinConstrainToPcf(std::vector<std::string>&);
  virtual bool Route();
  virtual bool TimingAnalysis();
  bool TimingAnalysisHelper(const QLDeviceTarget&, const std::string&);
  virtual bool PowerAnalysis();
  virtual bool GenerateBitstream();
  // Secure bitstream post-process (checksum -> ASCON -> BCH). Resolve which
  // stages to run from the settings JSON toggles and the `bitstream encode`
  // Tcl verb; run the vendored scripts/bitstream/aurora_bitstream_encode.py.
  // A post-process failure is logged but does not fail GenerateBitstream
  // (REQUIREMENTS.md §4.5). Returns false only on a hard invocation error.
  uint32_t ResolveBitstreamEncodeStages() const;
  [[nodiscard]] bool RunBitstreamEncode(uint32_t stages);
  bool GeneratePinConstraints(std::string& filepath_fpga_fix_pins_place_str);
  bool GenerateIOFloorPlanConstraints(bool forceOverwrite = false);
  /// Derive relative-macro constraints from the annotated post-synthesis
  /// netlist and merge them with the IO floorplan constraints into
  /// <project>_rpm_constraints.xml. Only called when annotated IP netlists
  /// are registered; the default flow's <project>_constraints.xml is never
  /// touched.
  bool GenerateRelMacroConstraints(const std::string& netlistFile);
  /// RPM-authoring project record, populated by the QL-extended
  /// `create_design <name> -rpm_ip -stub <f> ?-version v1_0?
  /// ?-catalog <dir>?` (a flag orthogonal to -type, which keeps meaning
  /// source kind + synthesis tool) and reset whenever a design is created. While
  /// active: the place stage emits the authoring inputs (--echo_file on,
  /// --write_flat_place, --flat_place_verbosity 2) and re-packages the IP on
  /// every success path of Placement() except `place clean`
  /// (PackageRpmAuthorProject). The IP
  /// name IS the project name; REL_MACRO_TYPE derives from it. Session-only
  /// state, stamped with its project: a project switch expires it
  /// (RpmAuthorProjectActive), and re-running create_design re-establishes
  /// it — batch scripts always do. See docs/development/relative_macro_placement/
  /// in aurora2 (AUTHORING_PROJECT_TYPE_PLAN.md).
  struct RpmAuthorProject {
    bool active = false;
    std::string name;               // == project name
    std::filesystem::path stub;     // absolute, validated at create
    std::string version;            // v<major>_<minor>
    std::filesystem::path catalog;  // absolute target catalog root
    std::filesystem::path project;  // the project this record belongs to
  };
  const RpmAuthorProject& RpmAuthor() const { return m_rpmAuthorProject; }
  void RpmAuthor(const RpmAuthorProject& record) {
    m_rpmAuthorProject = record;
  }
  /// True when the authoring record belongs to the CURRENTLY open project.
  /// The record is stamped with its project and expired lazily here — a
  /// session that switches projects without create_design (GUI
  /// open_project) must not author the old IP from the new project's
  /// artifacts. Same leak class and same lazy-expiry pattern as
  /// PruneRelIpBlifs().
  bool RpmAuthorProjectActive();
  /// Annotate + package the authoring project's IP from the current
  /// placement artifacts by driving
  /// scripts/rel_macro_placement/package_rpm_ip.py, then (re)load the
  /// target catalog. Called from Placement()'s success paths; a failure
  /// fails the stage ("placement succeeded; RPM packaging failed").
  bool PackageRpmAuthorProject();
  /// Clears per-design RPM state: netlists registered by an earlier design
  /// of the session (ip_add_to_design) must not leak -rel_ip_blif options
  /// into the next design's synthesis, and the authoring record is per
  /// design.
  bool CreateDesign(const std::string& name,
                    const std::string& type = std::string{}) override;
  virtual bool LoadDeviceData(const std::string& deviceName);
  virtual bool LicenseDevice(const std::string& deviceName);
  virtual bool DesignChanged(const std::string& synth_script,
                             const std::filesystem::path& synth_scrypt_path,
                             const std::filesystem::path& outputFile);
  virtual std::vector<std::string> GetCleanFiles(
      Action action, const std::string& projectName,
      const std::string& topModule) const;
  std::string GetYosysScriptTemplate() const;
  void FinishSynthesisScript(const ScriptRendererPtr& script);
  virtual std::string InitAnalyzeScript();
  virtual std::string FinishAnalyzeScript(const std::string& script);
  virtual std::string InitOpenFPGAScript();
  virtual std::string FinishOpenFPGAScript(const std::string& script);
  std::string GetSynplifyScriptTemplate() const;
  virtual std::filesystem::path FindSynthSDCPaths();
  virtual bool RegisterCommands(TclInterpreter* interp, bool batchMode);
  // The `otp` Tcl command: runs scripts/otp/run_otp.py with the bundled Python.
  bool RunOtp(bool clean, bool production);
  virtual std::pair<bool, std::string> IsDeviceSizeCorrect(
      const std::string& size) const;
  bool VerifyTargetDevice() const;
  static std::filesystem::path removeLog(FOEDAG::ProjectManager* projManager,
                                       const std::string& fileName);
  static std::filesystem::path copyLog(FOEDAG::ProjectManager* projManager,
                                       const std::string& srcFileName,
                                       const std::string& destFileName);
  std::filesystem::path m_yosysExecutablePath = "yosys";
  std::filesystem::path m_analyzeExecutablePath = "analyze";
#if UPSTREAM_UNUSED
  SynthesisType m_synthType = SynthesisType::Yosys;
#endif // #if UPSTREAM_UNUSED
  std::string m_yosysPluginLib;
  std::string m_yosysPlugin;
  std::string m_mapToTechnology;
  std::string m_perDeviceSynthOptions;
  std::string m_perDevicePnROptions;
  std::string m_synthesisType;  // QL, Yosys, ...
  std::filesystem::path m_openFpgaExecutablePath = "openfpga";
  std::filesystem::path m_vprExecutablePath = "vpr";
  std::filesystem::path m_staExecutablePath = "sta";
  std::filesystem::path m_pinConvExecutablePath = "pin_c";
  std::filesystem::path m_aurora_template_script_yosys_path;
  std::filesystem::path m_aurora_template_script_synplify_path;
  std::filesystem::path m_aurora_template_script_openfpga_path;
  // Annotated relative-placement IP netlists (registered via
  // ip_add_to_design). Empty in the default flow; every consumer is gated on
  // this so that projects without relative-placement IPs behave identically
  // to before. Valid only for the project recorded in m_relIpBlifsProject
  // (see PruneRelIpBlifs).
  std::vector<std::filesystem::path> m_relIpBlifs;
  // Index-aligned with m_relIpBlifs: the IP's blackbox stub source, empty
  // for the direct-netlist registration form. See AddRelIpBlif().
  std::vector<std::filesystem::path> m_relIpStubs;
  std::filesystem::path m_relIpBlifsProject;
  // See RpmAuthor().
  RpmAuthorProject m_rpmAuthorProject;
  /*!
   * \brief m_architectureFile
   * We required from user explicitly specify architecture file.
   */
  std::filesystem::path m_architectureFile = "";

  /*!
   * \brief m_OpenFpgaArchitectureFile
   * We required from user explicitly specify openfpga architecture file.
   */
  std::filesystem::path m_OpenFpgaArchitectureFile = "";
  std::filesystem::path m_OpenFpgaSimSettingFile = "";
  std::filesystem::path m_OpenFpgaBitstreamSettingFile = "";
  std::filesystem::path m_OpenFpgaRepackConstraintsFile = "";
  std::filesystem::path m_OpenFpgaFabricKeyFile = "";
  std::filesystem::path m_OpenFpgaPinMapXml = "";
  std::filesystem::path m_OpenFpgaBitstreamRemappingFile = "";
  std::filesystem::path m_SBMapsFile = "";
  std::filesystem::path m_SBTemplatesDir = "";
  std::string m_deviceSize;
  std::string m_customYosysScript;
  std::string m_pb_pin_fixup;

#ifdef ENABLE_INCREMENTAL_COMPILATION_FOR_STA
  CommandWrapperPtr BaseStaCommand();
#else // ENABLE_INCREMENTAL_COMPILATION_FOR_STA
  std::string BaseStaCommand();
#endif // ENABLE_INCREMENTAL_COMPILATION_FOR_STA
  virtual std::string BaseStaScript(std::string libFileName,
                                    std::string netlistFileName,
                                    std::string sdfFileName,
                                    std::string sdcFileName);
  /// Decides whether Verific parses the design: never for a Synplify project,
  /// else the explicit Tcl request if there was one, else the settings JSON.
  bool ResolveUseVerific();
  bool m_keepAllSignals = false;

private:
  std::vector<std::filesystem::path> m_TempFileList;
  std::filesystem::path m_cryptdbPath;

  BlifParser m_blifParser;

  /// Set only by the verific_parser Tcl command; unset means "not mentioned".
  std::optional<bool> m_useVerificFromTcl;
  std::unique_ptr<IncrementalBackend> m_incrementalBackend;
  IncrementalBackend& backend() const { return *m_incrementalBackend; }

  // AURORA_INCREMENTAL=engine selected the flow engine for this project.
  bool m_engineSelected = false;
  // Builders run in their describe form: no decryption, no floorplanning, no
  // script files written (aurora2 docs/specs/aurora-flow-engine §1.2.6).
  // Per thread: a GUI status query must not change a task running on the worker.
  static thread_local bool s_describeOnly;
  bool m_incrementalModeWarned = false;
  void selectIncrementalBackend();
  std::unique_ptr<IncrementalBackend> makeCppBackend();
  std::filesystem::path engineInstallRoot() const;
  EngineStageContext engineContext(const std::string& stage, const std::string& profile = {});
  std::vector<UpstreamCommand> engineUpstream(const std::string& stage);
  void invalidateEngineRecords(int taskId);
  // IO floorplanning as its own engine stage (row 1.11): the builder, the run,
  // and the decision, made once per task.
  struct FloorplanJob {
    std::string python;
    std::vector<std::string> args;
    CommandWrapperPtr command;  // describe form; built only under the engine
    bool deferred = false;  // AUTO/RESOURCES device not yet packed: nothing to do
    std::vector<std::filesystem::path> removeBeforeRun;
    // Repack constraints the script writes privately; their encrypted copy is kept.
    std::filesystem::path privateRepackOut;
  };
  static constexpr const char* REPACK_TEMPLATE_MASK = "repack_template_mask";
  std::optional<bool> m_floorplanOutcome;
  bool buildFloorplan(FloorplanJob& job);
  int runFloorplan(const FloorplanJob& job);
  bool engineFloorplan();
  // getPackingCommand() is building pack's command (BaseVprCommand's caller).
  bool m_buildingPack = false;
  // False, after saying why, when bitstream must not run before route.
  bool engineBitstreamHasRoute();
  // The layout an AUTO/CUSTOM pack resolved, for the stages after it (row 1.10).
  bool layoutResolvedInPack() const;
  void resetPackLayout();
  // Restores the members from pack_layout.json under the engine; false when the
  // device needs one and it cannot be read. Always true under cpp.
  bool restorePackLayout();
  bool writePackLayout(PackLayout layout);
  // pack_layout.json's device_layout.json for `target`, while it still holds.
  std::string packedDeviceLayout(const QLDeviceTarget& target);
  static const std::vector<std::pair<std::string, std::string>>& powerMetrics();
  // A BaseVprCommandLEGACY() string in the engine's describe form.
  CommandWrapperPtr wrapVprCommand(const std::string& command, const QLDeviceTarget& device);
  // Removes a stage's engine records (one profile, or all when empty).
  void invalidateEngineStage(const std::string& stage, const std::string& profile = {});
  void cleanRemovedStaProfiles(const std::map<std::string, QLDeviceTarget>& devices);
  // Bitstream's describe form, gathered while FinishOpenFPGAScript() builds the
  // script: decrypted files by mask and source digest, plain files as inputs.
  struct EngineTemp {
    std::filesystem::path path;
    std::string mask;
    std::string digest;
  };
  std::vector<EngineTemp> m_bitstreamTemps;
  // Per-process paths the script names that are neither inputs nor outputs, by mask.
  std::vector<std::pair<std::filesystem::path, std::string>> m_bitstreamMasks;
  std::vector<std::filesystem::path> m_bitstreamInputs;
  // The clock binding the stage has to compute before OpenFPGA runs; set by
  // FinishOpenFPGAScript() on a device with clock regions.
  std::optional<ClockBindingJob> m_clockBinding;
  bool RunClockBinding(const ClockBindingJob& job);
  std::string m_bitstreamVprCommand;
  void noteBitstreamTemp(const std::filesystem::path& temp, const std::string& mask,
                         const std::filesystem::path& source);
  CommandWrapperPtr describeBitstream(const std::string& command, const std::string& script);
  // The secure encode post-process, built then run; bitstream@encode under the engine.
  struct EncodeJob {
    std::string python;
    std::vector<std::string> args;
    std::vector<std::string> keyFiles;  // --ascon_key/--ascon_nonce/--ascon_ad values
    std::filesystem::path log;
    std::filesystem::path out;
    std::string banner;
  };
  bool buildBitstreamEncode(uint32_t stages, EncodeJob& job);
  bool runBitstreamEncode(const EncodeJob& job);
  CommandWrapperPtr describeBitstreamEncode(const EncodeJob& job);
  void engineBitstreamEncode(uint32_t stages);
  // GUI statuses under the engine: debounced, one plan off the GUI thread.
  std::unique_ptr<EngineStatusRefresh> m_statusRefresh;
  bool m_statusWarned = false;
  std::function<nlohmann::json()> describeEngineStatus();
  void applyEngineStatus(const nlohmann::json& answer);
  // The status sequence shared by both backends; `actual` answers per task.
  void applyTaskStatuses(const std::function<bool(int task)>& actual);
  CommandWrapperPtr getPowerCommand(const std::filesystem::path& exec,
                                    const std::vector<std::string>& modes,
                                    const QLDeviceTarget& device);
  // True, after printing why, when AURORA_FAULT_AFTER_TOOL names this stage under
  // the engine: the caller fails the task although its tool succeeded (T-015).
  bool faultAfterTool(const std::string& stage) const;
  void BeforeCompileTask(Action action) override;
  void AfterCompileTask(Action action, bool ok) override;
  // The run-wide lock (REQ-015, row 1.15a), under the engine only (NFR-001).
  bool BeginRun(bool& held) override;
  void EndRun() override;
  void TaskSequenceStarted() override;
  void TaskSequenceDone() override;
  // A --batch --script or --cmd run: it holds the lock from its first task to exit.
  bool batchScriptSession() const;
  EngineRunHolds m_runHolds{EngineRunLock::instance()};
  std::atomic<bool> m_runLockWarned{false};

  // [aurora2#1725 stage P4] Notes how synthesis left each RTL instance (validation.json,
  // via scripts/floorplanning/validate_instances.py), for the panel. Best-effort: without
  // an owner table it is skipped, and synthesis has already succeeded.
  bool RunValidateInstances();

  // [aurora2#1725] "<project>_floorplanning" -- the stem every artifact this feature
  // generates is named after, so a project directory shows at a glance which files the
  // floorplanning flow owns. Use this rather than rebuilding the string at each call
  // site; the device template gets it as ${FLOORPLANNING_PREFIX}.
  std::string FloorplanningPrefix();

  // Path to "<project>_floorplanning_<suffix>" inside the project directory.
  std::filesystem::path FloorplanningArtifact(const std::string& suffix);

  // atomsets.json, resolved to the name the device template actually wrote.
  std::filesystem::path FloorplanningAtomsets();

  // Absolute path to a script under <install>/scripts, or empty when it is not installed.
  // Never probes above <install>: from dev/ that reaches the source checkout and hides
  // scripts missing from the package.
  std::filesystem::path InstalledScript(const std::filesystem::path& rel_path);

  // [aurora2#1725] "<project>_floorplanning_stages.log" -- where the helper stages this
  // feature adds write what they have to say. They are diagnostics, not compile stages the
  // user asked for, so their chatter belongs in an artifact rather than in the console and
  // aurora.log, which is where it went at first and where master has nothing like it.
  std::filesystem::path FloorplanningStageLog();

  // Truncate the stage log, so it describes the run in progress and not the whole session.
  void ResetFloorplanningStageLog();

  // Run one helper script with its output appended to the stage log instead of echoed.
  // Returns the script's exit code.
  int RunFloorplanningStage(const std::string& command,
                            const std::vector<std::string>& args);

  // [aurora2#1725] What a floorplanning helper stage needs before it can run, and what
  // its caller should return when it cannot. `ready` false means "stop now and return
  // `result`" -- which is false for a missing script (a broken installation) and, for a
  // missing python, true: the stage is skipped after its compile step already succeeded.
  struct FloorplanningTool {
    std::filesystem::path script;
    std::filesystem::path python;
    bool ready = false;
    bool result = false;
  };

  // Locate one script under scripts/floorplanning/ and the interpreter to run it with.
  // `label` names the stage in the error text ("Instance validation"); `skipPhrase` is
  // the wording used when python is absent and the stage is skipped ("instance
  // validation").
  FloorplanningTool ResolveFloorplanningTool(const std::string& scriptName,
                                             const std::string& label,
                                             const std::string& skipPhrase);

  // [aurora2#1725 review F1] RunValidateInstances() and RunDesignResources() skip when there
  // is no owner table; say so once, as a warning, rather than from every stage.
  bool m_floorplanningVerificationWarned = false;
  void WarnFloorplanningVerificationUnavailable();

  // [aurora2#1725] The yosys that runs synthesis: TabbyCAD's for Verific, else the bundled one.
  std::filesystem::path SynthesisYosysExecutable();
  // [aurora2#1725] Whether that yosys's synthesis pass has an option (-owner_table);
  // its help is read once per binary, since an older plugin fails the whole run on an unknown option.
  bool SynthPassHasOption(const std::filesystem::path& yosys, const std::string& pass,
                          const std::string& option);
  std::map<std::string, std::string> m_synthPassHelp;

  // [aurora2#1725 stage P7] resource reporting -- writes design_resources.json, the one
  // schema the FloorPlanning UI sizes regions against, via
  // scripts/floorplanning/design_resources.py. Best-effort like RunValidateInstances()
  // above: a missing input skips the stage rather than failing an already-succeeded compile.
  //
  // How far the flow has got: after synthesis the counts come from the owner table (tier 1);
  // after placement also from the .net/.place (tier 2), when both are on disk.
  enum class FlowPoint { Synthesis, Placement };
  bool RunDesignResources(FlowPoint reached);

  // [aurora2#1725] The two reports above, only for a project that floorplans: its .qdc has a
  // set_region, or the Floor Planning panel is open.
  void RunFloorplanningReports(FlowPoint reached);
  // A .qdc whose first line is "# version 2.0" takes the v2 flow; anything else is legacy.
  bool QdcIsVersion2();
  bool QdcHasSetRegion();
  bool m_floorplanningPanelOpen = false;
  // [aurora2#3068] Synthesis writes the owner table only when the .qdc has a set_region, or
  // for the one synthesis the panel asked for; otherwise it is the legacy flow of 2026.3.
  bool UseFloorplanningSynthesisFlow();
  bool m_ownerTableRequested = false;
  bool m_standardSynthesisRequested = false;
  // Whether the last synthesis ran in the other flow, so it must run again.
  bool IsSynthesisFlowChanged();
  void WarnSynthesisFlowChanged();
  // Whether the last synthesis command built runs the floorplanning flow (owner table).
  bool m_synthesisFloorplanningFlow = false;
  std::string SynthPassName();
  bool SynthesisCanWriteOwnerTable();

  // [aurora2#1725 stage P7] False, with every failing atom on the console, when a listed
  // atom is not placed inside its partition's region; that fails placement.
  bool RunConstraintCompliance();

  std::unordered_map<int, CommandWrapperPtr> getSynthesisCommands();
  CommandWrapperPtr getPackingCommand();
  CommandWrapperPtr getPlacementCommand();
  // Clock-aware placement (aurora2 docs/development/clock_aware_placement): when the
  // device ships a clock-region file, Placement() runs clock-region-place instead of
  // one VPR command; the driver runs `command` itself, once per placement, and copies
  // the legal placement to the command's place file.
  bool RunClockAwarePlacement(const CommandWrapperPtr& command,
                              const std::filesystem::path& regionFile);
  // The second stored command of a clock-aware placement: the installed region file
  // (its digest changes with a device-data update), the final place file and the
  // clock pads.
  CommandWrapperPtr getClockRegionCommand(const std::filesystem::path& regionFile,
                                          const CommandWrapperPtr& vprCommand);
  // The value of `--option VALUE` or `--option=VALUE` in a command's argv; empty if absent.
  static std::string argvValue(const std::vector<std::string>& argv, const std::string& option);
  CommandWrapperPtr getRoutingCommand();      
#ifdef ENABLE_INCREMENTAL_COMPILATION_FOR_STA       
  CommandWrapperPtr getTimingAnalysisCommand(const QLDeviceTarget& current_device_sta, const std::string& profile);
#endif

  void invalidateTaskStatuses() override final;
  bool isSynthesisStatusActual();
  bool isPackingStatusActual();
  bool isPlacementStatusActual();
  bool isRoutingStatusActual();
#ifdef ENABLE_INCREMENTAL_COMPILATION_FOR_STA
  bool isTimingAnalysysStatusActual();
#endif

  void clearCompilationCache() override final;
  bool forceClearCompilationCache() override { return backend().clear(); }
  bool hasCompilationCache() const override final;

  const std::vector<std::string>& vprRedirectedWarnings() const;

  struct Offset {
    Offset() {}
    Offset(int col, int row): col(col), row(row) {}
    int col = 0;
    int row = 0;
  };
};

class VprArchitectureFileProfider {
public:
  VprArchitectureFileProfider(CompilerOpenFPGA_ql* compiler): m_compiler(compiler) {}
  ~VprArchitectureFileProfider();

  const std::filesystem::path& get();
  void clean();

private:
  CompilerOpenFPGA_ql* m_compiler = nullptr;
  std::filesystem::path m_architectureFile;
  bool m_isFileTemporary = false;

  const std::filesystem::path& error(const std::string& msg);
};

}  // namespace FOEDAG

#endif

// clang-format on
