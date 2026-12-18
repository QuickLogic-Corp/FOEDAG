#include <QByteArray>
#include <sstream>
#include <string>

#include "Compiler/Compiler.h"
#include "gtest/gtest.h"

using namespace FOEDAG;

namespace {
constexpr const char* ENV = "AURORA_VPR_RENDERER";
const std::string GUI = "vpr arch.xml d.blif --analysis --disp on";

class VprRenderer : public ::testing::Test {
 protected:
  void SetUp() override {
    m_had = qEnvironmentVariableIsSet(ENV);
    m_old = qgetenv(ENV);
    qunsetenv(ENV);
    m_compiler.SetOutStream(&m_out);
  }
  void TearDown() override {
    if (m_had)
      qputenv(ENV, m_old);
    else
      qunsetenv(ENV);
  }

  std::ostringstream m_out;
  Compiler m_compiler;

 private:
  bool m_had{false};
  QByteArray m_old;
};
}  // namespace

TEST_F(VprRenderer, UnsetKeepsTheCommand) {
  EXPECT_EQ(m_compiler.applyVprRenderer(GUI), GUI);
}

TEST_F(VprRenderer, ValidValueIsAppended) {
  for (const char* renderer : {"immediate", "deferred", "rhi"}) {
    qputenv(ENV, renderer);
    EXPECT_EQ(m_compiler.applyVprRenderer(GUI),
              GUI + " --renderer " + renderer);
  }
}

TEST_F(VprRenderer, EmptyValueIsIgnoredSilently) {
  qputenv(ENV, "");
  EXPECT_EQ(m_compiler.applyVprRenderer(GUI), GUI);
  EXPECT_EQ(m_out.str(), "");
}

TEST_F(VprRenderer, InvalidValueIsIgnoredWithAWarning) {
  for (const std::string renderer : {"bogus", "IMMEDIATE", "rhi --route"}) {
    qputenv(ENV, renderer.c_str());
    m_out.str("");
    EXPECT_EQ(m_compiler.applyVprRenderer(GUI), GUI);
    EXPECT_NE(m_out.str().find("WARNING: "), std::string::npos);
    EXPECT_NE(m_out.str().find("AURORA_VPR_RENDERER=" + renderer),
              std::string::npos);
  }
}

TEST_F(VprRenderer, InvalidValueWithoutDisplayDoesNotWarn) {
  qputenv(ENV, "bogus");
  m_compiler.applyVprRenderer("vpr arch.xml d.blif --place");
  EXPECT_EQ(m_out.str(), "");
}

TEST_F(VprRenderer, OnlyWithDisplayOn) {
  qputenv(ENV, "immediate");
  for (const std::string command :
       {"vpr arch.xml d.blif --place", "vpr arch.xml d.blif --disp off",
        "driver.py aurora spec.json"}) {
    EXPECT_EQ(m_compiler.applyVprRenderer(command), command);
  }
}

TEST_F(VprRenderer, ExplicitRendererWins) {
  qputenv(ENV, "immediate");
  const std::string command = GUI + " --renderer rhi";
  EXPECT_EQ(m_compiler.applyVprRenderer(command), command);
}
