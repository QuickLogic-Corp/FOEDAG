/*
Copyright 2026 QuickLogic team

GPL License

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

#include "Compiler/QLMetricsManager.h"

#include "gtest/gtest.h"

using namespace FOEDAG;

// The flow engine keys power on exactly the metrics it reads (REQ-122): a
// metric not found is null, and metrics not asked for stay out.
TEST(QLMetricsManager, snapshot_holds_the_named_metrics_only) {
  QLMetricsManager::MetricsMap metrics;
  AuroraMetrics found;
  found.found = true;
  found.string_value = "42";
  metrics["routing"]["num_input"] = found;
  AuroraMetrics missing;
  missing.string_value = "stale";
  metrics["routing"]["num_output"] = missing;
  AuroraMetrics other = found;
  other.string_value = "1.5";
  metrics["routing"]["time"] = other;

  const nlohmann::json values = QLMetricsManager::snapshot(
      metrics, {{"routing", "num_input"}, {"routing", "num_output"}, {"synthesis", "num_dff"}});
  EXPECT_EQ(values, nlohmann::json({{"routing.num_input", "42"},
                                    {"routing.num_output", nullptr},
                                    {"synthesis.num_dff", nullptr}}));
}

namespace {

// `stat -json A:top` of one design: 2 whitebox sdffre, 1 $lut, 1 BRAM, 1 DSPV4 ALU.
// Yosys 0.70 counts the whitebox flip-flops as submodules, not in num_cells.
const char* kStatYosys070 = R"JSON({
   "creator": "Yosys 0.70 (git sha1 28ba3cb92-dirty, Release, GNU /usr/bin/g++ 15.2.0)",
   "invocation": "stat -json A:top ",
   "modules": {
      "\\top": {
         "num_wires":         9,
         "num_memories":      0,
         "num_memory_bits":   0,
         "num_cells":         3,
         "num_submodules":       2,
         "num_cells_by_type": {
            "$lut": 1,
            "QL_DSP4_ALU_ADD": 1,
            "SDP_ECC36K_BRAM_A_X18_B_X9_nonsplit": 1,
            "sdffre": 2
         }
      }
   }
})JSON";

// The same design on Yosys 0.55: no num_submodules, and num_cells counts all 5.
const char* kStatYosys055 = R"JSON({
   "creator": "Yosys 0.55 (git sha1 60f126cd0, g++ 13.3.0-6ubuntu2~24.04.1 -fPIC -O3)",
   "invocation": "stat -json A:top ",
   "modules": {
      "\\top": {
         "num_wires":         9,
         "num_memories":      0,
         "num_memory_bits":   0,
         "num_cells":         5,
         "num_cells_by_type": {
            "$lut": 1,
            "QL_DSP4_ALU_ADD": 1,
            "SDP_ECC36K_BRAM_A_X18_B_X9_nonsplit": 1,
            "sdffre": 2
         }
      }
   }
})JSON";

AuroraMetrics statMetric(const std::string& field, const std::string& cell_types) {
  AuroraMetrics metric;
  metric.type = "int";
  metric.source = "yosys_stat_json";
  metric.field = field;
  metric.cell_types = cell_types;
  return metric;
}

AuroraMetrics regexMetric(const std::string& regex, const std::string& match_type) {
  AuroraMetrics metric;
  metric.type = "int";
  metric.regex = regex;
  metric.match_type = match_type;
  return metric;
}

}  // namespace

TEST(QLMetricsManager, stat_json_cell_counts_include_whitebox_submodules) {
  for (const char* stat : {kStatYosys070, kStatYosys055}) {
    AuroraMetrics cells = statMetric("", ".");
    QLMetricsManager::evaluateMetric(cells, stat);
    EXPECT_TRUE(cells.found);
    EXPECT_EQ(cells.string_value, "5");

    AuroraMetrics ffs = statMetric("", "^sdffre$");
    QLMetricsManager::evaluateMetric(ffs, stat);
    EXPECT_EQ(ffs.string_value, "2");
  }
}

TEST(QLMetricsManager, stat_json_cell_types_sum_every_matching_type) {
  AuroraMetrics bram = statMetric("", "^(TDP|SDP)(_ECC)?36K_BRAM_");
  QLMetricsManager::evaluateMetric(bram, kStatYosys070);
  EXPECT_TRUE(bram.found);
  EXPECT_EQ(bram.string_value, "1");

  AuroraMetrics dsp = statMetric("", "^QL_DSP4_ALU_");
  QLMetricsManager::evaluateMetric(dsp, kStatYosys070);
  EXPECT_EQ(dsp.string_value, "1");

  // no cell of the type is a count of 0 that was found, not a missing value
  AuroraMetrics fifo = statMetric("", "^(TDP|SDP)(_ECC)?36K_FIFO");
  QLMetricsManager::evaluateMetric(fifo, kStatYosys070);
  EXPECT_TRUE(fifo.found);
  EXPECT_EQ(fifo.string_value, "0");
}

TEST(QLMetricsManager, stat_json_field_reads_the_top_module) {
  AuroraMetrics memories = statMetric("num_memories", "");
  QLMetricsManager::evaluateMetric(memories, kStatYosys070);
  EXPECT_TRUE(memories.found);
  EXPECT_EQ(memories.string_value, "0");

  AuroraMetrics wires = statMetric("num_wires", "");
  QLMetricsManager::evaluateMetric(wires, kStatYosys055);
  EXPECT_EQ(wires.string_value, "9");

  // num_submodules is new in 0.70
  AuroraMetrics submodules = statMetric("num_submodules", "");
  QLMetricsManager::evaluateMetric(submodules, kStatYosys055);
  EXPECT_FALSE(submodules.found);
  EXPECT_EQ(submodules.string_value, "0");
}

TEST(QLMetricsManager, stat_json_unusable_input_is_not_found) {
  const char* two_modules = R"({"modules": {"\\a": {"num_cells": 1}, "\\b": {"num_cells": 2}}})";
  const char* no_modules = R"({"modules": {}})";
  for (const char* stat : {"not json", "", two_modules, no_modules}) {
    AuroraMetrics cells = statMetric("num_cells", "");
    QLMetricsManager::evaluateMetric(cells, stat);
    EXPECT_FALSE(cells.found) << stat;
    EXPECT_EQ(cells.string_value, "0") << stat;
  }
  AuroraMetrics bad = statMetric("", "(");
  QLMetricsManager::evaluateMetric(bad, kStatYosys070);
  EXPECT_FALSE(bad.found);
}

TEST(QLMetricsManager, regex_last_takes_the_last_match) {
  const std::string log =
      "Found and reported 32 problems.\nmore\nFound and reported 0 problems.\n";
  AuroraMetrics last = regexMetric("Found and reported\\s*(\\d+)\\s+problems", "last");
  QLMetricsManager::evaluateMetric(last, log);
  EXPECT_TRUE(last.found);
  EXPECT_EQ(last.string_value, "0");

  AuroraMetrics first = regexMetric("Found and reported\\s*(\\d+)\\s+problems", "first");
  QLMetricsManager::evaluateMetric(first, log);
  EXPECT_EQ(first.string_value, "32");
}

TEST(QLMetricsManager, regex_units_and_misses) {
  AuroraMetrics time = regexMetric("took ([0-9.]+) (seconds)", "first");
  time.type = "double";
  QLMetricsManager::evaluateMetric(time, "# SA Placement took 0.49 seconds\n");
  EXPECT_EQ(time.string_value, "0.49");
  EXPECT_EQ(time.value_units, "seconds");

  AuroraMetrics missing = regexMetric("absent (\\d+)", "first");
  missing.type = "string";
  QLMetricsManager::evaluateMetric(missing, "nothing here");
  EXPECT_FALSE(missing.found);
  EXPECT_EQ(missing.string_value, "not-available");

  AuroraMetrics bad = regexMetric("(", "first");
  QLMetricsManager::evaluateMetric(bad, "text");
  EXPECT_FALSE(bad.found);
}

TEST(QLMetricsManager, unusable_stat_json_says_why) {
  const std::string missing_msg =
      "synthesis stat JSON not found. A custom Yosys script must mark the top module";
  testing::internal::CaptureStdout();
  EXPECT_FALSE(QLMetricsManager::checkStatJson(nullptr));
  EXPECT_NE(testing::internal::GetCapturedStdout().find(missing_msg), std::string::npos);

  const std::string empty = "\n";
  testing::internal::CaptureStdout();
  EXPECT_FALSE(QLMetricsManager::checkStatJson(&empty));
  EXPECT_NE(testing::internal::GetCapturedStdout().find(missing_msg), std::string::npos);

  const std::string two = R"({"modules": {"\\top": {}, "\\sub": {}}})";
  testing::internal::CaptureStdout();
  EXPECT_FALSE(QLMetricsManager::checkStatJson(&two));
  EXPECT_NE(testing::internal::GetCapturedStdout().find(
                "synthesis stat JSON not usable: expected 1 module, found 2."),
            std::string::npos);

  const std::string good = kStatYosys070;
  testing::internal::CaptureStdout();
  EXPECT_TRUE(QLMetricsManager::checkStatJson(&good));
  EXPECT_EQ(testing::internal::GetCapturedStdout(), "");
}

TEST(QLMetricsManager, unknown_match_type_says_why) {
  AuroraMetrics odd = regexMetric("took ([0-9.]+)", "middle");
  testing::internal::CaptureStdout();
  QLMetricsManager::evaluateMetric(odd, "took 1.5");
  EXPECT_NE(testing::internal::GetCapturedStdout().find("Unknown match_type for"), std::string::npos);
  EXPECT_FALSE(odd.found);
}
