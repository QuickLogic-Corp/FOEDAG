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

#include <string>

#include "Compiler/CompilerOpenFPGA_ql.h"
#include "gtest/gtest.h"

using namespace FOEDAG;

TEST(VerificLibraryFile, IsGiven) {
  for (const std::string filename :
       {"cells_sim.v", "dspv4_leaves_sim.v", "ql_dsp4_macros.v", "QL_DSP4.v", "ql_dsp4.v"}) {
    EXPECT_TRUE(CompilerOpenFPGA_ql::isVerificLibraryFile(filename)) << filename;
  }
}

TEST(VerificLibraryFileRefused, IsNotGiven) {
  for (const std::string filename :
       {"QL_DSP4_leaves.v", "dsp4_logical_map.v", "arith_map.v", "brams_map.v", "ffs_map.v",
        "README.md", "QL_DSP4.vh", "old_QL_DSP4.v", "QL_DPS4.v"}) {
    EXPECT_FALSE(CompilerOpenFPGA_ql::isVerificLibraryFile(filename)) << filename;
  }
}
