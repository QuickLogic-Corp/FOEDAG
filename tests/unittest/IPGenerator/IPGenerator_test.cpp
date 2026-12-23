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

#include "IPGenerate/IPGenerator.h"

#include <QTemporaryDir>
#include <algorithm>
#include <chrono>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include <filesystem>
#include <fstream>

#include "Compiler/Compiler.h"
#include "IPGenerate/IPCatalogBuilder.h"
#include "NewProject/ProjectManager/project_manager.h"
#include "ProjNavigator/tcl_command_integration.h"
#include "Tcl/TclInterpreter.h"
#include "Utils/PathUtils.h"
#include "gtest/gtest.h"

namespace FOEDAG {

TEST(IPGenerate, IpInstanceDupes) {
  // The goal of this test is to ensure that IPInstances are unique by
  // module_name If an instance is added with the same module_name, the old one
  // should be removed

  IPCatalog* ipCat = new IPCatalog();
  Compiler* compiler = new Compiler();
  IPGenerator* ipGen = new IPGenerator(PathUtils::instance().installDir(), ipCat, compiler);

  std::vector<Connector*> connections;
  std::vector<Value*> parameters;
  Constant* lrange = new Constant(0);
  Parameter* rrange = new Parameter("Width", 0);
  Range range(lrange, rrange);
  Port* port = new Port("clk", Port::Direction::Input, Port::Function::Clock,
                        Port::Polarity::High, range);
  connections.push_back(port);
  IPDefinition* def = new IPDefinition(IPDefinition::IPType::Other, "MOCK_IP",
                                       "MOCK_IP_wrapper", "path_to_nowhere",
                                       connections, parameters);
  IPDefinition* def2 = new IPDefinition(IPDefinition::IPType::Other, "MOCK_IP2",
                                        "MOCK_IP2_wrapper", "path_to_nowhere",
                                        connections, parameters);

  ipCat->addIP(def);

  EXPECT_EQ(ipGen->IPInstances().size(), 0)
      << "Ensure the IPInstances is empty so far";

  std::vector<SParameter> params;
  std::vector<SParameter> params2;

  // Add an ip instance
  IPInstance* instance = new IPInstance("duplicateName", "version_num", def,
                                        params, "module_name", "out_file");
  ipGen->AddIPInstance(instance);
  EXPECT_EQ(ipGen->IPInstances().size(), 1)
      << "Ensure the IPInstances count is now 1";

  // Add exact same IP
  ipGen->AddIPInstance(instance);
  EXPECT_EQ(ipGen->IPInstances().size(), 1)
      << "Ensure the IPInstances count is still 1";

  // Add IP with similar values
  IPInstance* instance2 = new IPInstance("duplicateName", "version_num", def,
                                         params, "module_name", "out_file");
  ipGen->AddIPInstance(instance2);
  EXPECT_EQ(ipGen->IPInstances().size(), 1)
      << "Ensure the IPInstances count is still 1";

  // Add IP with different values, but same module name. These are previews
  // (not generated), so the newer one replaces the older.
  IPInstance* instance3 = new IPInstance("newName", "newVersion", def2, params2,
                                         "module_name", "newPath");
  ipGen->AddIPInstance(instance3);
  EXPECT_EQ(ipGen->IPInstances().size(), 1)
      << "A preview of another version replaces the old preview";

  // Add IP same values, but diff module name
  IPInstance* instance4 = new IPInstance("duplicateName", "version_num", def,
                                         params, "NEW_MODULE_NAME", "out_file");
  ipGen->AddIPInstance(instance4);
  EXPECT_EQ(ipGen->IPInstances().size(), 2)
      << "Ensure the IPInstances count is now 2";
}

// One module name, two versions of an IP: fpu_addsub_generator_v1_0 and _v2_0
// both default to the name fpu_addsub_generator.
class IpInstanceVersionClash : public ::testing::Test {
 protected:
  void SetUp() override {
    compiler = new Compiler();
    compiler->SetInterpreter(&interp);
    ipGen = new IPGenerator(PathUtils::instance().installDir(), new IPCatalog(),
                            compiler);
    v1 = new IPDefinition(IPDefinition::IPType::Other, "ip_v1_0", "ip_wrapper",
                          "path_to_nowhere", {}, {});
    v2 = new IPDefinition(IPDefinition::IPType::Other, "ip_v2_0", "ip_wrapper",
                          "path_to_nowhere", {}, {});
  }
  IPInstance* Make(IPDefinition* def, const std::string& version,
                   bool generated) {
    std::vector<SParameter> params;
    auto* inst = new IPInstance(def->Name(), version, def, params, "shared",
                                "out");
    inst->Generated(generated);
    return inst;
  }
  TclInterpreter interp;
  Compiler* compiler{};
  IPGenerator* ipGen{};
  IPDefinition* v1{};
  IPDefinition* v2{};
};

TEST_F(IpInstanceVersionClash, RealInstanceOfAnotherVersionIsRejected) {
  IPInstance* real1 = Make(v1, "v1_0", true);
  ASSERT_TRUE(ipGen->AddIPInstance(real1));
  IPInstance* real2 = Make(v2, "v2_0", true);
  EXPECT_FALSE(ipGen->AddIPInstance(real2));
  EXPECT_EQ(ipGen->IPInstances().size(), 1);
  EXPECT_EQ(ipGen->GetIPInstance("shared"), real1);
  const std::string result = Tcl_GetStringResult(interp.getInterp());
  EXPECT_NE(result.find("'shared' is already used by ip_v1_0 (v1_0)"),
            std::string::npos)
      << result;
  delete real2;
}

TEST_F(IpInstanceVersionClash, RealInstanceReplacesPreviewOfAnotherVersion) {
  // The accum case: opening the v1_0 dialog must not capture the name.
  ASSERT_TRUE(ipGen->AddIPInstance(Make(v1, "v1_0", false)));
  IPInstance* real2 = Make(v2, "v2_0", true);
  EXPECT_TRUE(ipGen->AddIPInstance(real2));
  EXPECT_EQ(ipGen->IPInstances().size(), 1);
  EXPECT_EQ(ipGen->GetIPInstance("shared"), real2);
}

TEST_F(IpInstanceVersionClash, PreviewDoesNotDisplaceRealInstance) {
  IPInstance* real1 = Make(v1, "v1_0", true);
  ASSERT_TRUE(ipGen->AddIPInstance(real1));
  EXPECT_TRUE(ipGen->AddIPInstance(Make(v2, "v2_0", false)));
  EXPECT_EQ(ipGen->IPInstances().size(), 2);
  EXPECT_EQ(ipGen->GetIPInstance("shared"), real1);
}

TEST_F(IpInstanceVersionClash, VersionCaseIsIgnored) {
  // The GUI passes v1_0 and scripts pass V1_0: that is a reconfigure.
  ASSERT_TRUE(ipGen->AddIPInstance(Make(v1, "v1_0", true)));
  IPInstance* again = Make(v1, "V1_0", true);
  EXPECT_TRUE(ipGen->AddIPInstance(again));
  EXPECT_EQ(ipGen->IPInstances().size(), 1);
  EXPECT_EQ(ipGen->GetIPInstance("shared"), again);
}

// remove_ip and delete_ip of a name no instance has: a Tcl error, not a crash.
TEST_F(IpInstanceVersionClash, RemovingAnUnknownModuleIsATclError) {
  // remove_ip only looks at the instance when there is a project manager.
  ProjectManager* pm = new ProjectManager{};
  compiler->setGuiTclSync(new TclCommandIntegration{pm, nullptr});
  ASSERT_TRUE(ipGen->RegisterCommands(&interp, true));
  IPInstance* real = Make(v1, "v1_0", true);
  ASSERT_TRUE(ipGen->AddIPInstance(real));

  for (const std::string command : {"remove_ip", "delete_ip"}) {
    int code = TCL_OK;
    interp.evalCmd(command + " nosuch", &code);
    EXPECT_EQ(code, TCL_ERROR) << command;
    const std::string result = Tcl_GetStringResult(interp.getInterp());
    EXPECT_NE(result.find("'nosuch'"), std::string::npos) << result;
  }
  EXPECT_EQ(ipGen->GetIPInstance("shared"), real);

  int code = TCL_ERROR;
  interp.evalCmd("remove_ip shared", &code);
  EXPECT_EQ(code, TCL_OK);
  EXPECT_TRUE(ipGen->IPInstances().empty());
}

// The Configure IP dialog's preview (configure_ip -template) must not add an
// instance, nor replace one of the same module name.
TEST(IPGenerate, PreviewIsKeptApartFromInstances) {
  IPCatalog* ipCat = new IPCatalog();
  Compiler* compiler = new Compiler();
  IPGenerator* ipGen =
      new IPGenerator(PathUtils::instance().installDir(), ipCat, compiler);
  std::vector<Connector*> connections;
  std::vector<Value*> parameters;
  IPDefinition* def = new IPDefinition(IPDefinition::IPType::Other, "MOCK_IP",
                                       "MOCK_IP_wrapper", "path_to_nowhere",
                                       connections, parameters);
  ipCat->addIP(def);
  std::vector<SParameter> params;

  IPInstance* fifo_a =
      new IPInstance("MOCK_IP", "v1_0", def, params, "fifo_a", "out");
  ipGen->AddIPInstance(fifo_a);
  IPInstance* reconfigure =
      new IPInstance("MOCK_IP", "v1_0", def, params, "fifo_a", "tmp");
  ipGen->AddIPInstance(reconfigure, true);
  IPInstance* opened =
      new IPInstance("MOCK_IP", "v1_0", def, params, "MOCK_IP", "tmp");
  ipGen->AddIPInstance(opened, true);

  ASSERT_EQ(ipGen->IPInstances().size(), 1);
  EXPECT_EQ(ipGen->IPInstances().front(), fifo_a);
  EXPECT_EQ(ipGen->PreviewInstance(), opened);
}

#ifdef __APPLE__
namespace fs = std::filesystem;

// An install in a temporary directory, with fake Pythons that log each call
// and answer the migen probe like a working one unless told otherwise.
class SystemPython : public ::testing::Test {
 protected:
  enum Kind { Works, FailsMigen, PrintsNoise, IsSlow };

  void SetUp() override {
    for (const char* name :
         {"PATH", "DEVELOPER_DIR", "PYTHONHOME", "PYTHONPATH"})
      m_oldEnv[name] = qgetenv(name);
    ASSERT_TRUE(m_dir.isValid());
    m_root = fs::canonical(m_dir.path().toStdString());
    fs::create_directories(Packages());
    fs::create_directories(m_root / "envs" / "python3.8");
    qputenv("PATH", (m_root / "path").c_str());
    qputenv("DEVELOPER_DIR", (m_root / "tools").c_str());
    qunsetenv("PYTHONHOME");
    qunsetenv("PYTHONPATH");
  }
  void TearDown() override {
    for (const auto& [name, value] : m_oldEnv) {
      if (value.isNull())
        qunsetenv(name);
      else
        qputenv(name, value);
    }
  }
  fs::path AddPython(const fs::path& path, Kind kind) {
    const fs::path python = m_root / path;
    fs::create_directories(python.parent_path());
    std::ofstream out(python);
    out << "#!/bin/sh\necho \"$DEVELOPER_DIR|$PYTHONHOME|$PYTHONPATH\" >> '"
        << (m_root / "calls").string() << "'\n";
    if (kind == PrintsNoise) out << "echo warning >&2\n";
    if (kind == IsSlow) out << "/bin/sleep 1\n";
    if (kind == FailsMigen) out << "case \"$2\" in *migen*) exit 1;; esac\n";
    out << "echo ok\n";
    out.close();
    fs::permissions(python, fs::perms::owner_all);
    return python;
  }
  // What each call saw: DEVELOPER_DIR|PYTHONHOME|PYTHONPATH.
  std::vector<std::string> Calls() const {
    std::ifstream in(m_root / "calls");
    std::vector<std::string> calls;
    for (std::string line; std::getline(in, line);) calls.push_back(line);
    return calls;
  }
  fs::path Packages() const {
    return m_root / "envs" / "litex" / "lib" / "python3.8" / "site-packages";
  }
  std::string Tools() const { return (m_root / "tools").string(); }
  fs::path Find() const { return IPCatalog::getPythonPath(m_root / "envs"); }
  // What the generators are run with.
  std::map<std::string, std::string> Environment() const {
    Compiler compiler;
    IPCatalog catalog;
    return IPGenerator(m_root, &catalog, &compiler).environment();
  }

  QTemporaryDir m_dir;
  fs::path m_root;
  std::map<const char*, QByteArray> m_oldEnv;
};

const char* const kBundled = "envs/litex/bin/python3.8";
const char* const kOnPath = "path/python3";
const char* const kTools = "tools/usr/bin/python3";

TEST_F(SystemPython, BundledIsPreferredAndKeepsItsHome) {
  const auto python = AddPython(kBundled, Works);
  AddPython(kOnPath, Works);
  EXPECT_EQ(Find(), python);
  const std::string home = (m_root / "envs" / "python3.8").string();
  EXPECT_EQ(Calls(), std::vector<std::string>{Tools() + "|" + home + "|"});
  const auto env = Environment();
  EXPECT_EQ(env.at("PYTHONHOME"), home);
  EXPECT_EQ(env.count("PYTHONPATH"), 0);
}

// Another Python cannot start with the home of the bundled 3.8, nor with one
// the user set for a different Python.
TEST_F(SystemPython, SystemOneGetsNoHomeAndTheBundledPackages) {
  qputenv("PYTHONHOME", "/elsewhere");
  qputenv("PYTHONPATH", "/mine");
  AddPython(kBundled, FailsMigen);
  const auto python = AddPython(kOnPath, Works);
  AddPython(kTools, Works);
  EXPECT_EQ(Find(), python);
  const std::string packages = Packages().string() + ":/mine";
  EXPECT_EQ(Calls().back(), Tools() + "||" + packages);
  const auto env = Environment();
  EXPECT_EQ(env.at("PYTHONHOME"), "");
  EXPECT_EQ(env.at("PYTHONPATH"), packages);
}

TEST_F(SystemPython, OneThatCannotRunTheGeneratorsIsSkipped) {
  AddPython(kOnPath, FailsMigen);
  const auto python = AddPython(kTools, Works);
  EXPECT_EQ(Find(), python);
}

// The generators print JSON, which any other output would break.
TEST_F(SystemPython, OneThatPrintsMoreIsSkipped) {
  AddPython(kOnPath, PrintsNoise);
  const auto python = AddPython(kTools, Works);
  EXPECT_EQ(Find(), python);
}

TEST_F(SystemPython, NoneUsableIsFoundOnlyOnce) {
  AddPython(kOnPath, FailsMigen);
  AddPython(kTools, FailsMigen);
  EXPECT_TRUE(Find().empty());
  EXPECT_TRUE(Find().empty());
  EXPECT_EQ(Calls().size(), 2);
}

// The GUI thread may ask while a catalog load is still testing on another.
TEST_F(SystemPython, SecondThreadWaitsForTheResult) {
  const auto python = AddPython(kOnPath, IsSlow);
  AddPython(kTools, FailsMigen);
  fs::path first;
  std::thread thread([&] { first = Find(); });
  while (Calls().empty())
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  EXPECT_EQ(Find(), python);
  thread.join();
  EXPECT_EQ(first, python);
  EXPECT_EQ(Calls().size(), 1);
}

// /usr/bin/python3 opens an install dialog when the developer tools are
// missing, unless DEVELOPER_DIR names a directory that does not exist.
TEST_F(SystemPython, WrapperCannotOpenTheInstallDialog) {
  AddPython(kOnPath, Works);
  Find();
  ASSERT_EQ(Calls().size(), 1);
  EXPECT_EQ(Calls().front().rfind("/nonexistent|", 0), 0);
}

TEST_F(SystemPython, StubOnPathIsReplacedByTheRealOne) {
  fs::create_directories(m_root / "path");
  fs::create_symlink("/usr/bin/python3", m_root / kOnPath);
  const auto python = AddPython(kTools, Works);
  EXPECT_EQ(Find(), python);
}

TEST_F(SystemPython, MigenIsNotNeededWithoutTheBundledPackages) {
  fs::remove_all(m_root / "envs");
  const auto python = AddPython(kOnPath, FailsMigen);
  EXPECT_EQ(Find(), python);
}
#endif  // __APPLE__

TEST(IPGenerate, CheckAllIPPath) {
  IPCatalog* ipCat = new IPCatalog();
  Compiler* compiler = new Compiler();
  IPGenerator* ipGen = new IPGenerator(PathUtils::instance().installDir(), ipCat, compiler);
  ProjectManager* pm = new ProjectManager{};
  Project::Instance()->setProjectName("testProject");
  compiler->setGuiTclSync(new TclCommandIntegration{pm, nullptr});

  std::vector<Connector*> connections;
  std::vector<Value*> parameters;
  Constant* lrange = new Constant(0);
  Parameter* rrange = new Parameter("Width", 0);
  Range range(lrange, rrange);
  Port* port = new Port("clk", Port::Direction::Input, Port::Function::Clock,
                        Port::Polarity::High, range);
  connections.push_back(port);
  IPDefinition* def = new IPDefinition(IPDefinition::IPType::Other, "MOCK_IP",
                                       "MOCK_IP_wrapper", "path_to_nowhere",
                                       connections, parameters);

  ipCat->addIP(def);

  EXPECT_EQ(ipGen->IPInstances().size(), 0)
      << "Ensure the IPInstances is empty so far";

  std::vector<SParameter> params;
  std::vector<SParameter> params2;

  // Add an ip instance
  IPInstance* instance = new IPInstance("duplicateName", "version_num", def,
                                        params, "module_name", "out_file");
  ipGen->AddIPInstance(instance);

  EXPECT_EQ(ipGen->GetBuildDir(instance),
            "run_1/IPs/path_to_nowhere/module_name");

  EXPECT_EQ(ipGen->GetSimDir(instance),
            "run_1/IPs/path_to_nowhere/module_name/sim");

  EXPECT_EQ(ipGen->GetSimArtifactsDir(instance),
            "run_1/IPs/simulation/path_to_nowhere/module_name");

  EXPECT_EQ(ipGen->GetCachePath(instance),
            "run_1/IPs/path_to_nowhere/module_name/MOCK_IP_module_name.json");

  EXPECT_EQ(ipGen->GetTmpCachePath(instance),
            "run_1/IPs/.tmp/path_to_nowhere/module_name/"
            "MOCK_IP_module_name.json");

  EXPECT_EQ(ipGen->GetTmpPath(), "run_1/IPs/.tmp");

  EXPECT_EQ(ipGen->GetProjectIPsPath(), "run_1/IPs");
}

TEST(IPGenerate, RemoveDefinitionsUnderRoot) {
  // A device switch unloads the previous device's catalog root: only the
  // definitions under that root leave the catalog, and a definition of the
  // same name from another root can then be added.
  IPCatalog catalog;
  const std::filesystem::path base =
      std::filesystem::temp_directory_path() / "foedag_remove_defs_test";
  auto generator = [&base](const std::string& root, const std::string& ip) {
    return base / root / "quicklogic" / "ip" / ip / "v1_0" / (ip + "_gen.py");
  };
  auto definition = [](const std::string& name,
                       const std::filesystem::path& path) {
    return new IPDefinition(IPDefinition::IPType::LiteXGenerator, name, name,
                            path, {}, {});
  };
  IPDefinition* deviceA = definition("rpm_ip_v1_0", generator("devA", "rpm_ip"));
  IPDefinition* installed =
      definition("soft_ip_v1_0", generator("installed", "soft_ip"));
  // Shares "devA" as a string prefix but is a different directory.
  IPDefinition* sibling =
      definition("other_ip_v1_0", generator("devAB", "other_ip"));
  ASSERT_TRUE(catalog.addIP(deviceA));
  ASSERT_TRUE(catalog.addIP(installed));
  ASSERT_TRUE(catalog.addIP(sibling));

  EXPECT_EQ(catalog.removeDefinitionsUnder(base / "devA"), 1u);
  EXPECT_EQ(catalog.Definition("rpm_ip_v1_0"), nullptr);
  EXPECT_EQ(catalog.Definition("soft_ip_v1_0"), installed);
  EXPECT_EQ(catalog.Definition("other_ip_v1_0"), sibling);
  EXPECT_EQ(catalog.Definitions().size(), 2u);
  // The retired definition is still a valid object.
  EXPECT_EQ(deviceA->Name(), "rpm_ip_v1_0");

  IPDefinition* deviceB = definition("rpm_ip_v1_0", generator("devB", "rpm_ip"));
  EXPECT_TRUE(catalog.addIP(deviceB));
  EXPECT_EQ(catalog.Definition("rpm_ip_v1_0"), deviceB);

  EXPECT_EQ(catalog.removeDefinitionsUnder(base / "nothing_here"), 0u);
}

TEST(IPParameterValidate, IntRange) {
  IPParameter p("Width", "Width", "8", IPParameter::ParamType::Int);
  p.SetRange({"1", "16"});
  std::string err;

  EXPECT_TRUE(p.Validate("8", err)) << err;
  EXPECT_TRUE(p.Validate("1", err)) << err;   // inclusive lower bound
  EXPECT_TRUE(p.Validate("16", err)) << err;  // inclusive upper bound
  EXPECT_TRUE(p.Validate("", err)) << err;    // empty -> default

  EXPECT_FALSE(p.Validate("0", err));
  EXPECT_FALSE(p.Validate("17", err));
  EXPECT_FALSE(p.Validate("abc", err));
  EXPECT_FALSE(p.Validate("8.5", err));  // not an integer
}

TEST(IPParameterValidate, FloatRange) {
  IPParameter p("Freq", "Freq", "1.0", IPParameter::ParamType::Float);
  p.SetRange({"0.5", "2.5"});
  std::string err;

  EXPECT_TRUE(p.Validate("1.5", err)) << err;
  EXPECT_TRUE(p.Validate("0.5", err)) << err;
  EXPECT_TRUE(p.Validate("2.5", err)) << err;

  EXPECT_FALSE(p.Validate("0.4", err));
  EXPECT_FALSE(p.Validate("2.6", err));
  EXPECT_FALSE(p.Validate("notanumber", err));
}

TEST(IPParameterValidate, Bool) {
  IPParameter p("Enable", "Enable", "0", IPParameter::ParamType::Bool);
  std::string err;

  EXPECT_TRUE(p.Validate("0", err)) << err;
  EXPECT_TRUE(p.Validate("1", err)) << err;
  EXPECT_TRUE(p.Validate("true", err)) << err;
  EXPECT_TRUE(p.Validate("False", err)) << err;  // case-insensitive

  EXPECT_FALSE(p.Validate("2", err));
  EXPECT_FALSE(p.Validate("yes", err));
}

TEST(IPParameterValidate, Options) {
  IPParameter p("Mode", "Mode", "fast", IPParameter::ParamType::String);
  p.SetOptions({"fast", "slow", "auto"});
  std::string err;

  EXPECT_TRUE(p.Validate("fast", err)) << err;
  EXPECT_TRUE(p.Validate("auto", err)) << err;

  EXPECT_FALSE(p.Validate("turbo", err));
  EXPECT_FALSE(p.Validate("FAST", err));  // options are case-sensitive
}

TEST(IPParameterValidate, PlainTypes) {
  std::string err;

  // Int without a range still must be numeric.
  IPParameter i("Count", "Count", "0", IPParameter::ParamType::Int);
  EXPECT_TRUE(i.Validate("42", err)) << err;
  EXPECT_TRUE(i.Validate("-7", err)) << err;
  EXPECT_FALSE(i.Validate("x", err));

  // String accepts anything.
  IPParameter s("Label", "Label", "", IPParameter::ParamType::String);
  EXPECT_TRUE(s.Validate("anything goes", err)) << err;

  // FilePath content is not validated (mirrors the GUI).
  IPParameter f("File", "File", "", IPParameter::ParamType::FilePath);
  EXPECT_TRUE(f.Validate("/no/such/path", err)) << err;
}

TEST(IPParameterValidate, DependencyGating) {
  // field_with_dep depends on the boolean bool_for_dep, and has a [1,10] range.
  IPParameter dep("field_with_dep", "field_with_dep", "27",
                  IPParameter::ParamType::Int);
  dep.SetRange({"1", "10"});
  dep.SetDependencies({"bool_for_dep"});

  // Dependency off -> inactive (so its out-of-range default 27 is ignored);
  // dependency on -> active.
  EXPECT_FALSE(dep.IsActive({{"bool_for_dep", "0"}}));
  EXPECT_TRUE(dep.IsActive({{"bool_for_dep", "1"}}));

  // A dependency missing from the map is treated as false -> inactive.
  EXPECT_FALSE(dep.IsActive({}));

  // Statically disabled fields are inactive regardless of dependencies.
  IPParameter sd("x", "x", "5", IPParameter::ParamType::Int);
  sd.SetRange({"1", "10"});
  sd.SetDisable("true");
  EXPECT_FALSE(sd.IsActive({{"bool_for_dep", "1"}}));

  // "1" is treated as disabled too (same boolean interpretation as deps).
  IPParameter sd1("x1", "x1", "5", IPParameter::ParamType::Int);
  sd1.SetDisable("1");
  EXPECT_FALSE(sd1.IsActive({{"bool_for_dep", "1"}}));

  IPParameter en("y", "y", "5", IPParameter::ParamType::Int);
  en.SetDisable("false");
  EXPECT_TRUE(en.IsActive({{"bool_for_dep", "1"}}));

  // A field with no dependencies and no static disable is always active.
  IPParameter plain("z", "z", "5", IPParameter::ParamType::Int);
  EXPECT_TRUE(plain.IsActive({}));

  // Multiple dependencies: active only when ALL controlling bools are true.
  IPParameter md("multi_dep", "multi_dep", "0", IPParameter::ParamType::Int);
  md.SetDependencies({"a", "b"});
  EXPECT_FALSE(md.IsActive({{"a", "1"}, {"b", "0"}}));
  EXPECT_TRUE(md.IsActive({{"a", "1"}, {"b", "true"}}));  // case-insensitive
}

TEST(IPParameterValidate, Describe) {
  IPParameter eq("equation", "Equation", "AxB", IPParameter::ParamType::String);
  eq.SetOptions({"AxB", "AxB+CxD"});
  IPParameter aw("a_width", "A width", "32", IPParameter::ParamType::Int);
  aw.SetRange({"1", "32"});
  IPParameter rin("reg_in", "Reg In", "0", IPParameter::ParamType::Bool);

  EXPECT_EQ(eq.ParamTypeStr(), "string");
  EXPECT_EQ(aw.ParamTypeStr(), "int");
  EXPECT_EQ(rin.ParamTypeStr(), "bool");

  EXPECT_EQ(eq.ConstraintStr(), "choices: AxB, AxB+CxD");
  EXPECT_EQ(aw.ConstraintStr(), "range: [1, 32]");
  EXPECT_EQ(rin.ConstraintStr(), "");  // unconstrained bool

  std::vector<Value*> params{&eq, &aw, &rin};
  const std::string table = DescribeIPParameters(params);
  EXPECT_NE(table.find("equation"), std::string::npos);
  EXPECT_NE(table.find("(default: 32)"), std::string::npos);
  EXPECT_NE(table.find("range: [1, 32]"), std::string::npos);
  EXPECT_NE(table.find("choices: AxB, AxB+CxD"), std::string::npos);
  // One line per parameter (3 params -> 2 newline separators).
  EXPECT_EQ(std::count(table.begin(), table.end(), '\n'), 2);
}

// ---------------------------------------------------------------------------
// IP availability model (aurora2 #2246)
//
// These exercise the real manifest reader against real ip_manifest.json files
// on disk, the real availability rule against real IPDefinitions, and the real
// wrapper stamp against a real generated file. Nothing here is mocked: the
// only thing handed to the rule instead of being looked up is the device's
// identity, so the rule can be checked on more than the one device that
// happens to be installed.
// ---------------------------------------------------------------------------

namespace {
const std::filesystem::path kDummyGenerators =
    std::filesystem::path{FOEDAG_TEST_DATA_DIR} / "Testcases" / "IPGenerate" /
    "IP_Catalog" / "dummy_generators";

// readIPManifest() is given a generator script path and reads the manifest
// beside it, so only the directory has to exist.
std::filesystem::path manifestFixture(const std::string& name) {
  return kDummyGenerators / "manifests" / name / (name + "_gen.py");
}

IPAvailability readFixture(const std::filesystem::path& generator) {
  static Compiler* compiler = new Compiler();
  IPCatalogBuilder builder{compiler};
  return builder.readIPManifest(generator);
}

IPDefinition* makeIP(const std::string& name,
                     const IPAvailability& availability) {
  auto* def = new IPDefinition(IPDefinition::IPType::LiteXGenerator, name,
                               name + "_wrapper", "path_to_nowhere", {}, {});
  def->Availability(availability);
  return def;
}

IPGenerator::DeviceFacts onDevice(const std::string& name,
                                  const std::string& dspVersion) {
  return IPGenerator::DeviceFacts{true, name, dspVersion};
}

const IPGenerator::DeviceFacts kNoDevice{};
const char* const kSmokeDevice = "IDAHO-FPGA0806_WLBL";
}  // namespace

TEST(IPManifest, AbsentManifestIsDefaultedAndSaysSo) {
  // An IP that ships no manifest. REQ-018: this is a robustness rule for
  // third-party and field installs, not the shipping configuration, so it has
  // to stay distinguishable from a manifest that says "production".
  const auto availability = readFixture(kDummyGenerators / "RapidSilicon" /
                                        "IP" / "axi_ram" / "V1_0" /
                                        "axi_ram_gen.py");
  EXPECT_FALSE(availability.manifestPresent);
  EXPECT_EQ(availability.maturity, IPAvailability::Maturity::Production);
  EXPECT_TRUE(availability.requiredDspVersion.empty());
  EXPECT_FALSE(availability.requirementUnverifiable);
  EXPECT_TRUE(availability.manifestWarning.empty());
}

TEST(IPManifest, ProductionManifest) {
  const auto availability = readFixture(manifestFixture("production"));
  EXPECT_TRUE(availability.manifestPresent);
  EXPECT_EQ(availability.maturity, IPAvailability::Maturity::Production);
  EXPECT_TRUE(availability.requiredDspVersion.empty());
  EXPECT_FALSE(availability.requirementUnverifiable);
  EXPECT_TRUE(availability.manifestWarning.empty());
}

TEST(IPManifest, PreviewManifestCarriesItsNote) {
  const auto availability = readFixture(manifestFixture("preview"));
  EXPECT_EQ(availability.maturity, IPAvailability::Maturity::Preview);
  EXPECT_EQ(availability.maturityNote,
            "characterisation is incomplete above 100 MHz");
  EXPECT_TRUE(availability.requiredDspVersion.empty());
  EXPECT_FALSE(availability.requirementUnverifiable);
  EXPECT_TRUE(availability.manifestWarning.empty());
}

TEST(IPManifest, PreviewWithoutANoteIsStillPreview) {
  const auto availability = readFixture(manifestFixture("preview_no_note"));
  EXPECT_EQ(availability.maturity, IPAvailability::Maturity::Preview);
  EXPECT_TRUE(availability.maturityNote.empty());
}

TEST(IPManifest, RequiresDspVersion) {
  const auto availability = readFixture(manifestFixture("requires_dsp2"));
  EXPECT_EQ(availability.requiredDspVersion, "2_0");
  EXPECT_FALSE(availability.requirementUnverifiable);
  EXPECT_EQ(availability.maturity, IPAvailability::Maturity::Production);
}

TEST(IPManifest, EmptyRequiresBlockGatesNothing) {
  // An explicit, well-formed "no requirements" - not the same as unreadable.
  const auto availability = readFixture(manifestFixture("empty_requires"));
  EXPECT_TRUE(availability.requiredDspVersion.empty());
  EXPECT_FALSE(availability.requirementUnverifiable);
  EXPECT_TRUE(availability.manifestWarning.empty());
}

TEST(IPManifest, MalformedJsonDoesNotErodeTheFabricGate) {
  // Fail open on visibility, never on the gate: we cannot see whether this
  // manifest declared a requirement, so it must not read as "ungated".
  const auto availability = readFixture(manifestFixture("malformed"));
  EXPECT_TRUE(availability.manifestPresent);
  EXPECT_TRUE(availability.requirementUnverifiable);
  EXPECT_EQ(availability.maturity, IPAvailability::Maturity::Production);
  EXPECT_FALSE(availability.manifestWarning.empty());
}

TEST(IPManifest, NonObjectManifestDoesNotErodeTheFabricGate) {
  const auto availability = readFixture(manifestFixture("not_an_object"));
  EXPECT_TRUE(availability.manifestPresent);
  EXPECT_TRUE(availability.requirementUnverifiable);
  EXPECT_EQ(availability.manifestWarning,
            "Manifest is not a JSON object; its fabric requirement cannot be "
            "read.");
}

TEST(IPManifest, RequiresThatIsNotAnObjectIsReported) {
  const auto availability = readFixture(manifestFixture("requires_not_object"));
  EXPECT_TRUE(availability.requirementUnverifiable);
  EXPECT_TRUE(availability.requiredDspVersion.empty());
  EXPECT_EQ(availability.manifestWarning,
            "Manifest \"requires\" is not an object; the fabric requirement "
            "cannot be read.");
}

TEST(IPManifest, RequiresDspVersionOfTheWrongTypeIsReported) {
  // "dsp_version": 2 must not quietly become "no requirement" - that is how a
  // DSPV2 IP ends up instantiated on a DSPV1 fabric.
  const auto availability = readFixture(manifestFixture("requires_wrong_type"));
  EXPECT_TRUE(availability.requirementUnverifiable);
  EXPECT_TRUE(availability.requiredDspVersion.empty());
  EXPECT_EQ(availability.manifestWarning,
            "Manifest \"requires.dsp_version\" is not a string; the fabric "
            "requirement cannot be read.");
}

TEST(IPManifest, UnknownRequiresKeyIsReported) {
  // "requires" is a closed set, so a typo'd key is a missing gate, not an
  // ignorable extension.
  const auto availability =
      readFixture(manifestFixture("requires_unknown_key"));
  EXPECT_TRUE(availability.requirementUnverifiable);
  EXPECT_TRUE(availability.requiredDspVersion.empty());
  EXPECT_EQ(availability.manifestWarning,
            "Manifest \"requires\" contains unknown key \"dsp_versoin\"; the "
            "fabric requirement cannot be read.");
}

TEST(IPManifest, UnknownRequiresKeyKeepsTheVersionItDidRead) {
  // The forward-compatibility case: a newer ipgenerator adds a second requires
  // key. The dsp_version we understood must survive, or the IP silently
  // becomes ungated on an older FOEDAG.
  const auto availability = readFixture(manifestFixture("requires_extra_key"));
  EXPECT_EQ(availability.requiredDspVersion, "2_0");
  EXPECT_TRUE(availability.requirementUnverifiable);
  EXPECT_EQ(availability.manifestWarning,
            "Manifest \"requires\" contains unknown key \"bram_version\"; the "
            "fabric requirement cannot be read.");
}

TEST(IPManifest, MalformedDspVersionValueIsRejected) {
  // "2.0" instead of "2_0" - the DSPV1.1 spelling copied from DSP_TYPE. Taken
  // literally it matches no device and hides the IP from its own fabric.
  const auto availability = readFixture(manifestFixture("requires_bad_version"));
  EXPECT_TRUE(availability.requirementUnverifiable);
  EXPECT_TRUE(availability.requiredDspVersion.empty());
  EXPECT_EQ(availability.manifestWarning,
            "Manifest \"requires.dsp_version\" value \"2.0\" is not of the "
            "form <major>_<minor>; the fabric requirement cannot be read.");
}

TEST(IPManifest, UnknownMaturityIsTreatedAsProduction) {
  const auto availability = readFixture(manifestFixture("unknown_maturity"));
  EXPECT_EQ(availability.maturity, IPAvailability::Maturity::Production);
  // Maturity is allowed to fail open; the fabric gate is not involved.
  EXPECT_FALSE(availability.requirementUnverifiable);
  EXPECT_EQ(availability.manifestWarning,
            "Manifest declares unknown maturity \"experimental\"; treated as "
            "production.");
}

TEST(IPManifest, NewerSchemaHonoursTheFieldsItKnows) {
  const auto availability = readFixture(manifestFixture("newer_schema"));
  EXPECT_EQ(availability.maturity, IPAvailability::Maturity::Preview);
  EXPECT_EQ(availability.maturityNote, "from the future");
  EXPECT_EQ(availability.requiredDspVersion, "2_0");
  // A newer schema is not an error: the IP stays fully usable.
  EXPECT_FALSE(availability.requirementUnverifiable);
  EXPECT_TRUE(availability.manifestWarning.empty());
}

TEST(IPAvailabilityGate, AbsentManifestIsFlaggedAsDefaulted) {
  IPCatalog catalog;
  IPDefinition* def = makeIP("axi_ram_V1_0", IPAvailability{});
  catalog.addIP(def);

  const auto status = IPGenerator::EvaluateAvailability(
      def, &catalog, onDevice(kSmokeDevice, "1_0"));
  EXPECT_TRUE(status.available);
  EXPECT_TRUE(status.listed);
  EXPECT_EQ(status.state, "production");
  EXPECT_EQ(status.reason,
            "no ip_manifest.json; defaulted to production with no fabric "
            "requirement.");
}

TEST(IPAvailabilityGate, UngatedManifestIsAvailableEverywhere) {
  IPCatalog catalog;
  IPDefinition* def =
      makeIP("axi_ram_V1_0", readFixture(manifestFixture("production")));
  catalog.addIP(def);

  const auto status = IPGenerator::EvaluateAvailability(
      def, &catalog, onDevice(kSmokeDevice, "1_0"));
  EXPECT_TRUE(status.available);
  EXPECT_EQ(status.reason, "available on all devices.");
}

TEST(IPAvailabilityGate, MatchingFabricIsAvailableAndSaysSo) {
  IPCatalog catalog;
  IPAvailability requiresV1;
  requiresV1.manifestPresent = true;
  requiresV1.requiredDspVersion = "1_0";
  IPDefinition* def = makeIP("dsp_generator_v1_0", requiresV1);
  catalog.addIP(def);

  const auto status = IPGenerator::EvaluateAvailability(
      def, &catalog, onDevice(kSmokeDevice, "1_0"));
  EXPECT_TRUE(status.available);
  EXPECT_TRUE(status.listed);
  EXPECT_EQ(status.reason,
            "requires DSPV1 fabric; device IDAHO-FPGA0806_WLBL provides "
            "DSPV1.");
}

TEST(IPAvailabilityGate, FabricMismatchNamesTheCauseAndTheAlternative) {
  IPCatalog catalog;
  IPAvailability requiresV1;
  requiresV1.manifestPresent = true;
  requiresV1.requiredDspVersion = "1_0";
  catalog.addIP(makeIP("dsp_generator_v1_0", requiresV1));
  // The v2 requirement comes off a real manifest file on disk.
  IPDefinition* v2 = makeIP("dsp_generator_v2_0",
                            readFixture(manifestFixture("requires_dsp2")));
  catalog.addIP(v2);

  const auto status = IPGenerator::EvaluateAvailability(
      v2, &catalog, onDevice(kSmokeDevice, "1_0"));
  EXPECT_FALSE(status.available);
  EXPECT_FALSE(status.listed);
  EXPECT_EQ(status.state, "unavailable");
  // This is the exact line ip_catalog <name> and configure_ip print.
  EXPECT_EQ(v2->Name() + " " + status.reason,
            "dsp_generator_v2_0 requires DSPV2 fabric; device "
            "IDAHO-FPGA0806_WLBL provides DSPV1. Use dsp_generator_v1_0 on "
            "this device.");
}

TEST(IPAvailabilityGate, AlternativeIsFoundWithAnUppercaseVersionMarker) {
  // Catalog directories use both "v1_0" and "V1_0"; the suggestion must not
  // depend on which.
  IPCatalog catalog;
  IPAvailability requiresV1;
  requiresV1.manifestPresent = true;
  requiresV1.requiredDspVersion = "1_0";
  catalog.addIP(makeIP("dsp_generator_V1_0", requiresV1));
  IPDefinition* v2 = makeIP("dsp_generator_V2_0",
                            readFixture(manifestFixture("requires_dsp2")));
  catalog.addIP(v2);

  const auto status = IPGenerator::EvaluateAvailability(
      v2, &catalog, onDevice(kSmokeDevice, "1_0"));
  EXPECT_EQ(v2->Name() + " " + status.reason,
            "dsp_generator_V2_0 requires DSPV2 fabric; device "
            "IDAHO-FPGA0806_WLBL provides DSPV1. Use dsp_generator_V1_0 on "
            "this device.");
}

TEST(IPAvailabilityGate, AlternativeLookupRespectsTheSuffixBounds) {
  // The "_v<version>" arithmetic is easy to get wrong at the edges. None of
  // these names carries the required version as a suffix, so none may claim a
  // sibling - even though a plausible one is sitting in the catalog.
  IPCatalog catalog;
  IPAvailability requiresV1;
  requiresV1.manifestPresent = true;
  requiresV1.requiredDspVersion = "1_0";
  catalog.addIP(makeIP("dsp_generator_v1_0", requiresV1));
  catalog.addIP(makeIP("_v1_0", requiresV1));
  catalog.addIP(makeIP("v1_0", requiresV1));

  for (const char* name : {
           "v2_0",                   // shorter than the suffix
           "_v2_0",                  // exactly the suffix, no stem left
           "dsp_generator_x2_0",     // right length, wrong marker character
           "dsp_generator_v2_0_ext"  // version is not at the end
       }) {
    IPDefinition* def =
        makeIP(name, readFixture(manifestFixture("requires_dsp2")));
    catalog.addIP(def);
    const auto status = IPGenerator::EvaluateAvailability(
        def, &catalog, onDevice(kSmokeDevice, "1_0"));
    EXPECT_FALSE(status.available) << name;
    EXPECT_NE(status.reason.find("No version of this IP targets this device."),
              std::string::npos)
        << name << ": " << status.reason;
  }
}

TEST(IPAvailabilityGate, FabricMismatchWithNoSiblingSaysThereIsNone) {
  IPCatalog catalog;
  IPDefinition* v2 = makeIP("dsp_generator_v2_0",
                            readFixture(manifestFixture("requires_dsp2")));
  catalog.addIP(v2);

  const auto status = IPGenerator::EvaluateAvailability(
      v2, &catalog, onDevice(kSmokeDevice, "1_0"));
  EXPECT_FALSE(status.available);
  EXPECT_EQ(v2->Name() + " " + status.reason,
            "dsp_generator_v2_0 requires DSPV2 fabric; device "
            "IDAHO-FPGA0806_WLBL provides DSPV1. No version of this IP targets "
            "this device.");
}

TEST(IPAvailabilityGate, MinorFabricVersionsAreSpelledOut) {
  IPCatalog catalog;
  IPAvailability requiresV11;
  requiresV11.manifestPresent = true;
  requiresV11.requiredDspVersion = "1_1";
  IPDefinition* def = makeIP("dsp_generator_v1_1", requiresV11);
  catalog.addIP(def);

  const auto status =
      IPGenerator::EvaluateAvailability(def, &catalog, onDevice("SOMEDEV", "2_0"));
  EXPECT_FALSE(status.available);
  EXPECT_EQ(def->Name() + " " + status.reason,
            "dsp_generator_v1_1 requires DSPV1.1 fabric; device SOMEDEV "
            "provides DSPV2. No version of this IP targets this device.");
}

TEST(IPAvailabilityGate, NoDeviceSelectedListsEverythingAndAnnotates) {
  // REQ-015: with no device selected the gate must not run against a
  // default-constructed target - the IP is listed and the situation is stated.
  IPCatalog catalog;
  IPDefinition* v2 = makeIP("dsp_generator_v2_0",
                            readFixture(manifestFixture("requires_dsp2")));
  catalog.addIP(v2);

  const auto status = IPGenerator::EvaluateAvailability(v2, &catalog, kNoDevice);
  EXPECT_TRUE(status.available);
  EXPECT_TRUE(status.listed);
  EXPECT_EQ(status.state, "production");
  EXPECT_EQ(status.reason,
            "requires DSPV2 fabric; no device is selected, so availability is "
            "not evaluated.");
}

TEST(IPAvailabilityGate, UnreadableRequirementIsReportedNotErased) {
  // The malformed manifest must not present as a clean, ungated production IP.
  IPCatalog catalog;
  IPDefinition* def =
      makeIP("dsp_generator_v2_0", readFixture(manifestFixture("malformed")));
  catalog.addIP(def);

  const auto status = IPGenerator::EvaluateAvailability(
      def, &catalog, onDevice(kSmokeDevice, "1_0"));
  // Nothing hidden, nothing that would build rejected...
  EXPECT_TRUE(status.available);
  EXPECT_TRUE(status.listed);
  // ...but the gate is not silently assumed to have passed.
  EXPECT_TRUE(status.unverified);
  EXPECT_NE(status.reason.find(
                "fabric requirement could not be read from ip_manifest.json "
                "and has not been checked against device IDAHO-FPGA0806_WLBL."),
            std::string::npos)
      << status.reason;
  EXPECT_NE(IPGenerator::UnverifiedRequirementNotice(def).find(
                "IP dsp_generator_v2_0: the fabric requirement in "
                "ip_manifest.json could not be read, so it has not been "
                "checked against this device."),
            std::string::npos);
}

TEST(IPAvailabilityGate, PartlyReadableRequiresStillEnforcesWhatItRead) {
  // The must-not-regress case: dsp_version parsed fine, another key did not.
  // The gate has to run on what was read AND report that more may exist.
  IPCatalog catalog;
  IPAvailability requiresV1;
  requiresV1.manifestPresent = true;
  requiresV1.requiredDspVersion = "1_0";
  catalog.addIP(makeIP("dsp_generator_v1_0", requiresV1));
  IPDefinition* v2 = makeIP("dsp_generator_v2_0",
                            readFixture(manifestFixture("requires_extra_key")));
  catalog.addIP(v2);

  const auto status = IPGenerator::EvaluateAvailability(
      v2, &catalog, onDevice(kSmokeDevice, "1_0"));
  // Enforced, not waved through.
  EXPECT_FALSE(status.available);
  EXPECT_FALSE(status.listed);
  EXPECT_EQ(status.state, "unavailable");
  EXPECT_TRUE(status.unverified);
  EXPECT_EQ(v2->Name() + " " + status.reason,
            "dsp_generator_v2_0 requires DSPV2 fabric; device "
            "IDAHO-FPGA0806_WLBL provides DSPV1. Use dsp_generator_v1_0 on "
            "this device. Part of the \"requires\" block could not be read, so "
            "this IP may have further requirements that were not checked. "
            "Manifest \"requires\" contains unknown key \"bram_version\"; the "
            "fabric requirement cannot be read.");
  EXPECT_EQ(IPGenerator::UnverifiedRequirementNotice(v2),
            "IP dsp_generator_v2_0: part of the \"requires\" block in "
            "ip_manifest.json could not be read, so this IP may have further "
            "requirements that were not checked. Manifest \"requires\" "
            "contains unknown key \"bram_version\"; the fabric requirement "
            "cannot be read.");
}

TEST(IPAvailabilityGate, PartlyReadableRequiresIsStillUsableWhenTheGatePasses) {
  // Same manifest on the device it targets: available, but still flagged.
  IPCatalog catalog;
  IPDefinition* v2 = makeIP("dsp_generator_v2_0",
                            readFixture(manifestFixture("requires_extra_key")));
  catalog.addIP(v2);

  const auto status = IPGenerator::EvaluateAvailability(
      v2, &catalog, onDevice("SOMEDEV", "2_0"));
  EXPECT_TRUE(status.available);
  EXPECT_TRUE(status.listed);
  EXPECT_TRUE(status.unverified);
  EXPECT_NE(status.reason.find(
                "requires DSPV2 fabric; device SOMEDEV provides DSPV2."),
            std::string::npos)
      << status.reason;
  EXPECT_NE(status.reason.find("further requirements that were not checked."),
            std::string::npos)
      << status.reason;
}

TEST(IPAvailabilityGate, MalformedVersionValueDoesNotHideTheIP) {
  // Fail-closed check: "2.0" must not gate at all, on any device, rather than
  // gating against a value nothing can ever match.
  IPCatalog catalog;
  IPDefinition* def = makeIP(
      "dsp_generator_v2_0", readFixture(manifestFixture("requires_bad_version")));
  catalog.addIP(def);

  for (const char* deviceVersion : {"1_0", "2_0"}) {
    const auto status = IPGenerator::EvaluateAvailability(
        def, &catalog, onDevice("SOMEDEV", deviceVersion));
    EXPECT_TRUE(status.available) << deviceVersion;
    EXPECT_TRUE(status.listed) << deviceVersion;
    EXPECT_TRUE(status.unverified) << deviceVersion;
    EXPECT_EQ(status.reason.find("requires DSPV2.0"), std::string::npos)
        << status.reason;
  }
}

TEST(IPAvailabilityGate, UnreadableRequirementWithNoDeviceSaysSoToo) {
  IPCatalog catalog;
  IPDefinition* def = makeIP("dsp_generator_v2_0",
                             readFixture(manifestFixture("requires_wrong_type")));
  catalog.addIP(def);

  const auto status = IPGenerator::EvaluateAvailability(def, &catalog, kNoDevice);
  EXPECT_TRUE(status.unverified);
  EXPECT_NE(status.reason.find(
                "fabric requirement could not be read from ip_manifest.json "
                "and has not been checked (no device is selected)."),
            std::string::npos)
      << status.reason;
}

TEST(IPAvailabilityGate, PreviewIsAvailableAndStatesWhyItIsFlagged) {
  IPCatalog catalog;
  IPDefinition* def =
      makeIP("preview_ip_V1_0", readFixture(manifestFixture("preview")));
  catalog.addIP(def);

  const auto status = IPGenerator::EvaluateAvailability(
      def, &catalog, onDevice(kSmokeDevice, "1_0"));
  EXPECT_TRUE(status.available);
  EXPECT_TRUE(status.listed);
  EXPECT_TRUE(status.preview);
  EXPECT_EQ(status.state, "preview");
  EXPECT_EQ(status.reason,
            "available on all devices. Preview IP, not production-qualified: "
            "characterisation is incomplete above 100 MHz.");
  EXPECT_EQ(IPGenerator::PreviewNotice(def),
            "IP preview_ip_V1_0 is a preview IP and is not "
            "production-qualified: characterisation is incomplete above 100 "
            "MHz.");
}

TEST(IPAvailabilityGate, PreviewWithoutANoteStillWarns) {
  IPCatalog catalog;
  IPDefinition* def = makeIP("preview_ip_V1_0",
                             readFixture(manifestFixture("preview_no_note")));
  catalog.addIP(def);

  EXPECT_EQ(IPGenerator::PreviewNotice(def),
            "IP preview_ip_V1_0 is a preview IP and is not "
            "production-qualified.");
}

TEST(IPAvailabilityGate, UnknownMaturityLeavesTheIPUsableAndSaysWhy) {
  IPCatalog catalog;
  IPDefinition* def = makeIP("broken_ip_V1_0",
                             readFixture(manifestFixture("unknown_maturity")));
  catalog.addIP(def);

  const auto status = IPGenerator::EvaluateAvailability(
      def, &catalog, onDevice(kSmokeDevice, "1_0"));
  EXPECT_TRUE(status.available);
  EXPECT_TRUE(status.listed);
  EXPECT_FALSE(status.unverified);
  EXPECT_EQ(status.state, "production");
  EXPECT_EQ(status.reason,
            "available on all devices. Manifest declares unknown maturity "
            "\"experimental\"; treated as production.");
}

// --- wrapper stamp ---------------------------------------------------------

TEST(IPWrapperStamp, StampsTheGeneratedWrapperInPlace) {
  // The generators write "<module>_<version>.v"; getting that name wrong made
  // the stamp an undetectable no-op, so pin both the hit and the miss.
  const auto dir = std::filesystem::temp_directory_path() /
                   "foedag_stamp_test" / "src";
  std::filesystem::remove_all(dir.parent_path());
  std::filesystem::create_directories(dir);
  const auto wrapper = dir / "inst1_v2_0.v";
  {
    std::ofstream out(wrapper.string());
    out << "module inst1();\nendmodule\n";
  }

  Compiler compiler;
  const std::string line = "// WARNING: IP dsp_generator_v2_0 is a preview IP.";
  EXPECT_TRUE(
      IPGenerator::StampWrapperComment(&compiler, dir, "inst1_v2_0", line));

  // Closed before returning: Windows cannot replace or delete an open file.
  auto contents = [&wrapper] {
    std::ifstream in(wrapper.string());
    std::stringstream body;
    body << in.rdbuf();
    return body.str();
  };
  EXPECT_EQ(contents(), line + "\nmodule inst1();\nendmodule\n");

  // Re-stamping is a no-op rather than a second copy of the line.
  EXPECT_TRUE(
      IPGenerator::StampWrapperComment(&compiler, dir, "inst1_v2_0", line));
  EXPECT_EQ(contents(), line + "\nmodule inst1();\nendmodule\n");

  // The un-versioned name is what the first implementation looked for; it must
  // now report the miss instead of succeeding silently.
  EXPECT_FALSE(IPGenerator::StampWrapperComment(&compiler, dir, "inst1", line));

  std::filesystem::remove_all(dir.parent_path());
}

TEST(IPWrapperStamp, PreservesTheWrapperFileMode) {
  // The temporary is created 0666 & ~umask, so a naive rename widens a
  // read-only generated file.
  const auto dir =
      std::filesystem::temp_directory_path() / "foedag_stamp_mode" / "src";
  std::filesystem::remove_all(dir.parent_path());
  std::filesystem::create_directories(dir);
  const auto wrapper = dir / "inst1_v1_0.v";
  {
    std::ofstream out(wrapper.string());
    out << "module inst1();\nendmodule\n";
  }
  const auto mode = std::filesystem::perms::owner_read |
                    std::filesystem::perms::group_read |
                    std::filesystem::perms::others_read;
  std::filesystem::permissions(wrapper, mode,
                               std::filesystem::perm_options::replace);

  Compiler compiler;
  EXPECT_TRUE(IPGenerator::StampWrapperComment(&compiler, dir, "inst1_v1_0",
                                               "// WARNING: preview."));
  EXPECT_EQ(std::filesystem::status(wrapper).permissions(), mode);

  std::filesystem::permissions(wrapper, std::filesystem::perms::owner_write,
                               std::filesystem::perm_options::add);
  std::filesystem::remove_all(dir.parent_path());
}

TEST(IPWrapperStamp, LeavesNoTemporaryBehindWhenItCannotWrite) {
  const auto dir =
      std::filesystem::temp_directory_path() / "foedag_stamp_ro" / "src";
  std::filesystem::remove_all(dir.parent_path());
  std::filesystem::create_directories(dir);
  const auto wrapper = dir / "inst1_v1_0.v";
  {
    std::ofstream out(wrapper.string());
    out << "module inst1();\nendmodule\n";
  }
  // Read-only directory: the wrapper is found but the temporary cannot be
  // created, which is the "could not rewrite" case rather than "not found".
  std::filesystem::permissions(dir,
                               std::filesystem::perms::owner_read |
                                   std::filesystem::perms::owner_exec,
                               std::filesystem::perm_options::replace);

  Compiler compiler;
  const bool stamped = IPGenerator::StampWrapperComment(
      &compiler, dir, "inst1_v1_0", "// WARNING: preview.");

  std::filesystem::permissions(dir, std::filesystem::perms::owner_all,
                               std::filesystem::perm_options::add);
  if (!stamped) {  // skipped when the test runs as root, which ignores 0500
    EXPECT_FALSE(std::filesystem::exists(
        std::filesystem::path{wrapper.string() + ".stamp.tmp"}));
    std::ifstream in(wrapper.string());
    std::stringstream body;
    body << in.rdbuf();
    EXPECT_EQ(body.str(), "module inst1();\nendmodule\n");
  }
  std::filesystem::remove_all(dir.parent_path());
}

TEST(IPWrapperStamp, WrapperNameMatchesTheGeneratorConvention) {
  // Pins the derivation used at the call site: module name plus the catalog
  // version, which is where getIpInfoFromPath() gets the build directory too.
  const auto generator = kDummyGenerators / "RapidSilicon" / "IP" /
                         "preview_ip" / "V1_0" / "preview_ip_gen.py";
  const auto meta = FOEDAG::getIpInfoFromPath(generator);
  EXPECT_EQ(meta.version, "V1_0");
  EXPECT_EQ("inst1" + std::string("_") + meta.version, "inst1_V1_0");
}

// A project keeps building after its IP left every catalog: configure_ip falls
// back to the copy ipgenerate wrote earlier (FindGeneratedCopy).
// GeneratedCopyMatches is also what decides whether ipgenerate reuses the copy
// of an IP that is in a catalog.
class IpProjectCopy : public ::testing::Test {
 protected:
  void SetUp() override {
    root = std::filesystem::temp_directory_path() / "foedag_project_copy_test";
    std::filesystem::remove_all(root);
    std::filesystem::create_directories(root);
  }
  void TearDown() override { std::filesystem::remove_all(root); }

  // What ipgenerate leaves under `base` for IP ip_v1_0 and module `module`:
  // the cache file, holding `recordedLines` (JSON text, one "key": value line
  // each) ahead of the keys Generate() adds, and one source file. Returns the
  // <version> directory.
  std::filesystem::path MakeCopy(const std::filesystem::path& base,
                                 const std::string& module,
                                 const std::string& recordedLines = "") {
    const auto versionDir = base / "vendor" / "library" / "ip" / "v1_0";
    const auto copy = versionDir / module;
    std::filesystem::create_directories(copy / "src");
    std::ofstream(copy / "src" / (module + ".v"))
        << "module " << module << "();\nendmodule\n";
    std::ofstream(copy / ("ip_v1_0_" + module + ".json"))
        << "{\n"
        << recordedLines << "   \"build_dir\": \"" << base.generic_string()
        << "\",\n   \"build_name\": \"" << module
        << "\",\n   \"build\": true,\n   \"json\": \"ip_v1_0_" << module
        << ".json\",\n   \"netlists_fingerprint\": \"a.eblif:1:2;\",\n"
        << "   \"json_template\": false\n}\n";
    return versionDir;
  }

  static std::vector<SParameter> Params(
      std::initializer_list<std::pair<std::string, std::string>> values) {
    std::vector<SParameter> params;
    for (const auto& [name, value] : values) params.emplace_back(name, value);
    return params;
  }

  // No target device selected: the device of a copy is not compared.
  const std::string kNoDevice;
  const std::string kRecorded =
      "   \"width\": 8,\n   \"mode\": \"fast\",\n   \"sync\": true,\n"
      "   \"ratio\": 1.5,\n";
  std::filesystem::path root;
  std::string whyNot;
};

TEST_F(IpProjectCopy, FindsTheCopyOfTheModule) {
  const auto versionDir = MakeCopy(root, "fpu0");
  EXPECT_EQ(
      IPGenerator::FindGeneratedCopy(root, "ip_v1_0", "fpu0", {}, kNoDevice,
                                     &whyNot),
      versionDir);
  EXPECT_TRUE(whyNot.empty()) << whyNot;
}

TEST_F(IpProjectCopy, NoCopyIsReportedWithoutAReason) {
  EXPECT_TRUE(IPGenerator::FindGeneratedCopy(root, "ip_v1_0", "fpu0", {},
                                             kNoDevice, &whyNot)
                  .empty());
  EXPECT_TRUE(IPGenerator::FindGeneratedCopy(root / "missing", "ip_v1_0",
                                             "fpu0", {}, kNoDevice, &whyNot)
                  .empty());
  MakeCopy(root, "fpu0");
  // Another module, another IP, and the degenerate names.
  for (const auto& [ip, module] :
       std::vector<std::pair<std::string, std::string>>{{"ip_v1_0", "fpu1"},
                                                        {"ip_v2_0", "fpu0"},
                                                        {"ip_v1_0", ""},
                                                        {"", "fpu0"}}) {
    EXPECT_TRUE(IPGenerator::FindGeneratedCopy(root, ip, module, {}, kNoDevice,
                                               &whyNot)
                    .empty())
        << ip << " " << module;
  }
  EXPECT_TRUE(whyNot.empty()) << whyNot;
}

TEST_F(IpProjectCopy, AcceptsTheParametersItWasGeneratedWith) {
  const auto versionDir = MakeCopy(root, "fpu0", kRecorded);
  // 1.50 is the same number as the recorded 1.5.
  EXPECT_EQ(IPGenerator::FindGeneratedCopy(
                root, "ip_v1_0", "fpu0",
                Params({{"width", "8"},
                        {"mode", "fast"},
                        {"sync", "true"},
                        {"ratio", "1.50"}}),
                kNoDevice, &whyNot),
            versionDir)
      << whyNot;
}

TEST_F(IpProjectCopy, RefusesOtherParameters) {
  MakeCopy(root, "fpu0", kRecorded);
  const std::vector<std::vector<SParameter>> others{
      // one value changed
      Params({{"width", "16"}, {"mode", "fast"}, {"sync", "true"},
              {"ratio", "1.5"}}),
      // a string that only looks alike
      Params({{"width", "8"}, {"mode", "\"fast\""}, {"sync", "true"},
              {"ratio", "1.5"}}),
      // one parameter dropped
      Params({{"width", "8"}, {"mode", "fast"}, {"sync", "true"}}),
      // one parameter added
      Params({{"width", "8"}, {"mode", "fast"}, {"sync", "true"},
              {"ratio", "1.5"}, {"depth", "4"}}),
      // a key Generate() writes is not a parameter
      Params({{"width", "8"}, {"mode", "fast"}, {"sync", "true"},
              {"build", "true"}}),
      // none at all
      {}};
  for (const auto& params : others) {
    whyNot.clear();
    EXPECT_TRUE(IPGenerator::FindGeneratedCopy(root, "ip_v1_0", "fpu0", params,
                                               kNoDevice, &whyNot)
                    .empty());
    EXPECT_NE(whyNot.find("other parameters"), std::string::npos) << whyNot;
    EXPECT_NE(whyNot.find((root / "vendor" / "library" / "ip" / "v1_0" / "fpu0")
                              .string()),
              std::string::npos)
        << whyNot;
  }
}

TEST_F(IpProjectCopy, RefusesACopyItCannotUse) {
  const auto copy = MakeCopy(root, "fpu0") / "fpu0";
  std::filesystem::remove(copy / "src" / "fpu0.v");
  EXPECT_TRUE(IPGenerator::FindGeneratedCopy(root, "ip_v1_0", "fpu0", {},
                                             kNoDevice, &whyNot)
                  .empty());
  EXPECT_NE(whyNot.find("no source files"), std::string::npos) << whyNot;

  MakeCopy(root, "fpu0");
  std::ofstream(copy / "ip_v1_0_fpu0.json") << "{ not json";
  whyNot.clear();
  EXPECT_TRUE(IPGenerator::FindGeneratedCopy(root, "ip_v1_0", "fpu0", {},
                                             kNoDevice, &whyNot)
                  .empty());
  EXPECT_NE(whyNot.find("cannot be read"), std::string::npos) << whyNot;
}

TEST_F(IpProjectCopy, IgnoresThePreviewAndSimulationTrees) {
  // Both repeat the layout one level below the IPs root.
  MakeCopy(root / ".tmp", "fpu0");
  MakeCopy(root / "simulation", "fpu0");
  EXPECT_TRUE(IPGenerator::FindGeneratedCopy(root, "ip_v1_0", "fpu0", {},
                                             kNoDevice, &whyNot)
                  .empty());
  EXPECT_TRUE(whyNot.empty()) << whyNot;
}

TEST_F(IpProjectCopy, BuildDirAndFingerprintAreNotCompared) {
  // The fixture's cache file carries another build directory and a
  // netlists_fingerprint from an earlier version: neither is looked at.
  const auto copy = MakeCopy(root, "fpu0", kRecorded) / "fpu0";
  const auto params = Params(
      {{"width", "8"}, {"mode", "fast"}, {"sync", "true"}, {"ratio", "1.5"}});
  EXPECT_TRUE(IPGenerator::GeneratedCopyMatches(copy, "ip_v1_0", "fpu0", params,
                                                kNoDevice, &whyNot))
      << whyNot;

  EXPECT_FALSE(IPGenerator::GeneratedCopyMatches(
      copy, "ip_v1_0", "fpu0", Params({{"width", "16"}}), kNoDevice, &whyNot));
  EXPECT_NE(whyNot.find("other parameters"), std::string::npos) << whyNot;

  // Nothing generated for that module: not a copy, and no reason to give.
  whyNot.clear();
  EXPECT_FALSE(IPGenerator::GeneratedCopyMatches(
      copy.parent_path() / "other", "ip_v1_0", "other", params, kNoDevice,
      &whyNot));
  EXPECT_TRUE(whyNot.empty()) << whyNot;
}

TEST_F(IpProjectCopy, AStringIsComparedAsGenerateWroteIt) {
  // Generate() puts the argument between quotes as it is, so the file holds
  // the escape sequences the argument was typed with.
  const auto copy =
      MakeCopy(root, "fpu0", "   \"path\": \"a\\\\b\",\n") / "fpu0";
  EXPECT_TRUE(IPGenerator::GeneratedCopyMatches(
      copy, "ip_v1_0", "fpu0", Params({{"path", "a\\\\b"}}), kNoDevice,
      &whyNot))
      << whyNot;
  // Typed with one backslash, the argument reads back as a and a backspace,
  // which is not the recorded a\b.
  EXPECT_FALSE(IPGenerator::GeneratedCopyMatches(
      copy, "ip_v1_0", "fpu0", Params({{"path", "a\\b"}}), kNoDevice,
      &whyNot));
}

TEST_F(IpProjectCopy, ACopyBelongsToTheDeviceItWasGeneratedFor) {
  const std::string device = "   \"target_device\": \"fam/fdy/12nm/dev_a\",\n";
  const auto copy = MakeCopy(root, "fpu0", device) / "fpu0";
  EXPECT_TRUE(IPGenerator::GeneratedCopyMatches(copy, "ip_v1_0", "fpu0", {},
                                                "fam/fdy/12nm/dev_a", &whyNot))
      << whyNot;
  EXPECT_TRUE(IPGenerator::GeneratedCopyMatches(copy, "ip_v1_0", "fpu0", {},
                                                kNoDevice, &whyNot))
      << whyNot;

  EXPECT_FALSE(IPGenerator::GeneratedCopyMatches(
      copy, "ip_v1_0", "fpu0", {}, "fam/fdy/12nm/dev_b", &whyNot));
  EXPECT_NE(whyNot.find("fam/fdy/12nm/dev_a"), std::string::npos) << whyNot;
  EXPECT_TRUE(IPGenerator::FindGeneratedCopy(root, "ip_v1_0", "fpu0", {},
                                             "fam/fdy/12nm/dev_b", &whyNot)
                  .empty());

  // A copy that records no device, as one from before the device was
  // recorded, is taken for any device.
  const auto older = MakeCopy(root, "older") / "older";
  EXPECT_TRUE(IPGenerator::GeneratedCopyMatches(
      older, "ip_v1_0", "older", {}, "fam/fdy/12nm/dev_b", &whyNot))
      << whyNot;
}

TEST_F(IpProjectCopy, AnInstanceOnTheStandInResolvesToTheCopy) {
  const auto versionDir = MakeCopy(root, "fpu0", "   \"width\": 8,\n");
  auto params = Params({{"width", "8"}});
  ASSERT_EQ(IPGenerator::FindGeneratedCopy(root, "ip_v1_0", "fpu0", params,
                                           kNoDevice, &whyNot),
            versionDir);

  Compiler* compiler = new Compiler();
  IPGenerator* ipGen = new IPGenerator(PathUtils::instance().installDir(),
                                       new IPCatalog(), compiler);
  IPDefinition* standIn =
      new IPDefinition(IPDefinition::IPType::ProjectCopy, "ip_v1_0", "fpu0",
                       versionDir, {}, {});
  // No project here: the output location is what tells GetBuildDir() where
  // the IPs root is.
  ipGen->setIpOutputLocation("fpu0", "V1_0", root);
  IPInstance* instance =
      new IPInstance("ip_v1_0", "V1_0", standIn, params, "fpu0", root);
  instance->Generated(true);
  // The stand-in lists no parameters; the instance's are not "unknown".
  EXPECT_TRUE(ipGen->AddIPInstance(instance));
  EXPECT_EQ(ipGen->GetBuildDir(instance), versionDir / "fpu0");
  const auto files = ipGen->GetDesignFiles(instance);
  ASSERT_EQ(files.size(), 1u);
  EXPECT_EQ(files.front(), versionDir / "fpu0" / "src" / "fpu0.v");
}

}  // namespace FOEDAG
