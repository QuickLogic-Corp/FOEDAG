#include <FloorPlanning/DeviceGridDescriptor.h>

#include <FloorPlanning/DeviceGrid.h>
#include <FloorPlanning/QdcSerializer.h>
#include <FloorPlanning/Partition.h>
#include <FloorPlanning/SynthResourceExtractor.h>

#include <QPoint>
#include <QTemporaryDir>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>

#include "gtest/gtest.h"

namespace {

fp::DeviceGridDescriptorPtr descriptorFromJson(const std::string& deviceLayoutJson)
{
    // A fixed name in the shared temp dir can collide with a leftover file
    // from another user/run on a multi-user build box; a random suffix keeps
    // this path ours alone.
    static std::mt19937_64 rng(std::random_device{}());
    const std::string testName =
        ::testing::UnitTest::GetInstance()->current_test_info()->name();
    const std::filesystem::path layoutPath =
        std::filesystem::temp_directory_path() /
        ("fp_unittest_device_layout_" + testName + "_" +
         std::to_string(rng()) + ".json");

    bool wroteOk = false;
    {
        std::ofstream out(layoutPath);
        out << deviceLayoutJson;
        wroteOk = out.good();
    }
    if (!wroteOk) {
        ADD_FAILURE() << "failed to write test device_layout.json to " << layoutPath;
        return nullptr;
    }

    fp::DeviceGridDescriptorPtr descriptor =
        std::make_shared<fp::DeviceGridDescriptor>(layoutPath);

    std::filesystem::remove(layoutPath);

    return descriptor;
}

fp::DeviceGridDescriptorPtr genTestDescriptor()
{
    // Minimal device_layout.json: a 30x30 core (-> 32x32 grid) with DSP columns
    // at grid {7,20} and BRAM columns at grid {13,26}. dsp_cols/bram_cols are
    // 1-based core columns (grid column minus the IO border) -- already
    // resolved by QLDeviceLayoutInfo, so there is no CUSTOM-vs-flat spelling
    // left to choose between here.
    const std::string deviceLayoutJson = R"({
    "array_x": 30,
    "array_y": 30,
    "dsp_size": "1x3",
    "bram_size": "1x6",
    "dsp_cols": "6,19",
    "bram_cols": "12,25"
})";

    return descriptorFromJson(deviceLayoutJson);
}

std::string toString(const fp::HierarhyElements& elements)
{
    std::string result;
    for (const auto& element: elements.data()) {
        if (!result.empty()) {
            result += ",";
        }
        result += element.path;
        if (!element.isLeaf) {
            result += ".*";
        }
    }
    return result;
};

fp::HierarhyElements genTestElements()
{
    fp::HierarhyElements elements;
    elements.insert({fp::HierarhyElement{"dut.tri.el0.sub2", true},
                      fp::HierarhyElement{"dut.tri.el1", false},
                      fp::HierarhyElement{"dut.tri.el2", true},
                      fp::HierarhyElement{"top", false}});
    EXPECT_EQ("dut.tri.el0.sub2,dut.tri.el1.*,dut.tri.el2,top.*", toString(elements));
    return elements;
}

bool is_equal(const fp::Region& a, const fp::Region& b)
{
    if (a.id() != b.id()) {
        return false;
    }
    if (a.bottomLeftGridIndex() != b.bottomLeftGridIndex()) {
        return false;
    }
    if (a.bottomLeftTileIndex() != b.bottomLeftTileIndex()) {
        return false;
    }
    if (a.topRightGridIndex() != b.topRightGridIndex()) {
        return false;
    }
    // the rects could be slightly different, better to test comparison based on included tiles indexes
    // qInfo() << a.rect() << b.rect();
    // if (a.rect() != b.rect()) {
    //  return false;
    //}

    const std::unordered_map<fp::Tile::Index, fp::TilePtr>& at = a.tiles();
    const std::unordered_map<fp::Tile::Index, fp::TilePtr>& bt = b.tiles();
    bool isTilesIndexesSame =
        at.size() == bt.size() &&
        std::equal(at.begin(), at.end(),
                   bt.begin(),
                   [](auto& a, auto& b) {
                       return a.first == b.first;
                   });
    if (!isTilesIndexesSame) {
        return false;
    }
    return true;
}

bool is_equal(const fp::Partition& a, const fp::Partition& b)
{
    static auto regionsEqualByValue = [](const std::map<int, fp::RegionPtr>& a,
                                         const std::map<int, fp::RegionPtr>& b)->bool
    {
        if (a.size() != b.size()) {
            return false;
        }

        for (const auto& [keya, regiona]: a) {
            auto itb = b.find(keya);
            if (itb == b.end()) {
                return false;
            }

            const fp::RegionPtr& regionb = itb->second;
            if (!is_equal(*regiona, *regionb)) {
                return false;
            }
        }
        return true;
    };

    if (a.id() != b.id()) {
        return false;
    }
    if (a.name() != b.name()) {
        return false;
    }
    if (a.elements() != b.elements()) {
        return false;
    }
    if (!regionsEqualByValue(a.regions(), b.regions())) {
        return false;
    }
    return true;
}

std::optional<QPointF> findBottomLeftTilePoint(const fp::DeviceGrid& device, const fp::Tile::Index& idx)
{
    if (auto it = device.tiles().find(idx); it != device.tiles().end()) {
        const fp::TilePtr& tile = it->second;
        return tile->rect().bottomLeft();
    }
    if (auto it = device.tileFragments().find(idx); it != device.tileFragments().end()) {
        return device.bottomLeftPoint(idx);
    }

    return std::nullopt;
}

std::optional<QPointF> findTopRightTilePoint(const fp::DeviceGrid& device, const fp::Tile::Index& idx)
{
    if (auto it = device.tiles().find(idx); it != device.tiles().end()) {
        const fp::TilePtr& tile = it->second;
        return tile->rect().topRight();
    }
    if (auto it = device.tileFragments().find(idx); it != device.tileFragments().end()) {
        return device.topRightPoint(idx);
    }

    return std::nullopt;
}

bool test_partition(const fp::Tile::Index& bottomLeftIndex, const fp::Tile::Index& topRightIndex, const std::string& expectedRegionStr)
{
    std::cout << "testing " << expectedRegionStr << std::endl;
    fp::Partition::resetIdGenerator();
    fp::Region::resetIdGenerator();

    fp::DeviceGridDescriptorPtr descriptor = genTestDescriptor();

    fp::DeviceGrid device(descriptor);

    // create region
    std::optional<QPointF> bottomLeftPointOpt = findBottomLeftTilePoint(device, bottomLeftIndex);
    std::optional<QPointF> topRightPointOpt = findTopRightTilePoint(device, topRightIndex);

    fp::RegionPtr region = std::make_shared<fp::Region>(bottomLeftPointOpt.value(), topRightPointOpt.value());
    std::unordered_map<fp::Tile::Index, fp::TilePtr> tiles = device.findTiles(region->rect());
    region->setTiles(tiles);

    // create partition
    fp::PartitionPtr partition = std::make_shared<fp::Partition>("dummy");
    fp::HierarhyElements elements = genTestElements();
    for (const auto& element: elements) {
        partition->addElement(element);
    }
    partition->addRegion(region);

    device.addPartition(partition);

    QTemporaryDir dir;
    const std::string path = dir.filePath(QString::fromStdString(expectedRegionStr + ".qdc")).toStdString();
    fp::QdcSerializer qdc;
    qdc.save(device, path);

    fp::DeviceGrid newDevice(descriptor);

    std::vector<std::string> lines = qdc.readCommands(path);
    qdc.load(newDevice, lines);

    if(1 != lines.size()) {
        return false;
    }
    std::string expectedLine = "set_region " + toString(elements) + " " + expectedRegionStr + " " + partition->name();
    if (expectedLine != lines[0]) {
        return false;
    }
    if (1 != newDevice.partitions().size()) {
        return false;
    }

    // the data under pointer must be same but pointers must be different
    if (device.partitions().at(0) == newDevice.partitions().at(0)) {
        return false;
    }
    if (!is_equal(*device.partitions().at(0), *newDevice.partitions().at(0))) {
        return false;
    }

    return true;
}

} // namespace

TEST(FloorPlanningV1, resolvesFromDeviceLayoutJson)
{
    fp::DeviceGridDescriptorPtr descriptor = genTestDescriptor();

    ASSERT_FALSE(descriptor->hasError()) << descriptor->error().toStdString();

    EXPECT_EQ(descriptor->columns(), 32);
    EXPECT_EQ(descriptor->rows(), 32);
    EXPECT_EQ(descriptor->dspSize(), QSize(1, 3));
    EXPECT_EQ(descriptor->bramSize(), QSize(1, 6));
    EXPECT_TRUE(descriptor->isDspColumn(7));
    EXPECT_TRUE(descriptor->isDspColumn(20));
    EXPECT_TRUE(descriptor->isBramColumn(13));
    EXPECT_TRUE(descriptor->isBramColumn(26));
}

// A present-but-incomplete device_layout.json is malformed, not merely
// unresolved: it must be reported, naming the key, rather than silently
// producing a wrong-sized grid.
TEST(FloorPlanningV1, missingKeyIsReported)
{
    fp::DeviceGridDescriptorPtr descriptor = descriptorFromJson(R"({
    "array_x": 30,
    "dsp_size": "1x3",
    "bram_size": "1x6",
    "dsp_cols": "6,19",
    "bram_cols": "12,25"
})");

    ASSERT_TRUE(descriptor->hasError());
    EXPECT_NE(descriptor->error().indexOf("array_y"), -1)
        << descriptor->error().toStdString();
}

// TSMC12nm/EPSON carries neither bram nor dsp, so its package states no columns
// and no footprint for either block. That is a complete answer, not a malformed
// file: floorplanning must open instead of refusing (issue #2424).
TEST(FloorPlanningV1, emptyBlockSizeIsAcceptedWithoutColumns)
{
    fp::DeviceGridDescriptorPtr descriptor = descriptorFromJson(R"({
    "array_x": 30,
    "array_y": 30,
    "dsp_size": "",
    "bram_size": "",
    "dsp_cols": "",
    "bram_cols": ""
})");

    ASSERT_FALSE(descriptor->hasError()) << descriptor->error().toStdString();

    EXPECT_EQ(descriptor->columns(), 32);
    EXPECT_EQ(descriptor->rows(), 32);
    EXPECT_FALSE(descriptor->isDspColumn(7));
    EXPECT_FALSE(descriptor->isBramColumn(13));
    // no footprint was stated and none is invented - 1x1 would be a size this
    // device does not have
    EXPECT_FALSE(descriptor->isDspSupported());
    EXPECT_FALSE(descriptor->isBramSupported());
    EXPECT_FALSE(descriptor->dspSize().has_value());
    EXPECT_FALSE(descriptor->bramSize().has_value());
}

// A fabric can carry one block kind and not the other: dsp stated in full, bram
// absent. The dsp footprint must survive intact while bram stays unsupported.
TEST(FloorPlanningV1, oneBlockKindMayBeAbsent)
{
    fp::DeviceGridDescriptorPtr descriptor = descriptorFromJson(R"({
    "array_x": 30,
    "array_y": 30,
    "dsp_size": "1x3",
    "bram_size": "",
    "dsp_cols": "6,19",
    "bram_cols": ""
})");

    ASSERT_FALSE(descriptor->hasError()) << descriptor->error().toStdString();

    EXPECT_TRUE(descriptor->isDspSupported());
    EXPECT_EQ(descriptor->dspSize(), QSize(1, 3));
    EXPECT_TRUE(descriptor->isDspColumn(7));
    EXPECT_TRUE(descriptor->isDspColumn(20));

    EXPECT_FALSE(descriptor->isBramSupported());
    EXPECT_FALSE(descriptor->bramSize().has_value());
    EXPECT_FALSE(descriptor->isBramColumn(13));

    // the dsp column still builds 3-cell dsp tiles, and every other core column
    // is clb - nothing became a bram tile of unknown height
    fp::DeviceGrid device(descriptor);
    EXPECT_EQ(device.tile(fp::Tile::Index{7, 2})->type(), fp::Tile::Type::Dsp);
    EXPECT_EQ(device.tile(fp::Tile::Index{13, 2})->type(), fp::Tile::Type::Clb);
}

// The footprint is only optional because the block is absent. Columns without
// one would size every block in them wrong, so that stays reported.
TEST(FloorPlanningV1, emptyBlockSizeIsReportedWhenColumnsExist)
{
    fp::DeviceGridDescriptorPtr descriptor = descriptorFromJson(R"({
    "array_x": 30,
    "array_y": 30,
    "dsp_size": "1x3",
    "bram_size": "",
    "dsp_cols": "6,19",
    "bram_cols": "12,25"
})");

    ASSERT_TRUE(descriptor->hasError());
    EXPECT_NE(descriptor->error().indexOf("bram_size"), -1)
        << descriptor->error().toStdString();
}

TEST(FloorPlanningV1, saveLoadPartition)
{
    // clb
    EXPECT_TRUE(test_partition(fp::Tile::Index{2,4}, fp::Tile::Index{2,4}, "clb(2,4)"));
    // clb-clb
    EXPECT_TRUE(test_partition(fp::Tile::Index{2,2}, fp::Tile::Index{2,4}, "clb(2,2):clb(2,4)"));
    EXPECT_TRUE(test_partition(fp::Tile::Index{2,4}, fp::Tile::Index{4,4}, "clb(2,4):clb(4,4)"));
    // clb-dsp-clb
    EXPECT_TRUE(test_partition(fp::Tile::Index{6,2}, fp::Tile::Index{8,4}, "clb(6,2):clb(8,4)"));
    EXPECT_TRUE(test_partition(fp::Tile::Index{6,3}, fp::Tile::Index{9,5}, "clb(6,3):clb(9,5)"));
    // clb-bram-clb
    EXPECT_TRUE(test_partition(fp::Tile::Index{12,2}, fp::Tile::Index{14,8}, "clb(12,2):clb(14,8)"));
    EXPECT_TRUE(test_partition(fp::Tile::Index{12,3}, fp::Tile::Index{14,9}, "clb(12,3):clb(14,9)"));

    // dsp
    EXPECT_TRUE(test_partition(fp::Tile::Index{7,2}, fp::Tile::Index{7,2}, "dsp(7,2)"));
    // dsp-dsp
    EXPECT_TRUE(test_partition(fp::Tile::Index{7,2}, fp::Tile::Index{7,5}, "dsp(7,2):dsp(7,5)"));

    // bram
    EXPECT_TRUE(test_partition(fp::Tile::Index{13,2}, fp::Tile::Index{13,2}, "bram(13,2)"));
    // bram-bram
    EXPECT_TRUE(test_partition(fp::Tile::Index{13,2}, fp::Tile::Index{13,8}, "bram(13,2):bram(13,8)"));

    // dsp-clb
    EXPECT_TRUE(test_partition(fp::Tile::Index{7,2}, fp::Tile::Index{8,5}, "dsp(7,2):clb(8,5)"));

    // clb-dsp
    EXPECT_TRUE(test_partition(fp::Tile::Index{6,2}, fp::Tile::Index{7,2}, "clb(6,2):dsp(7,2)"));

    // bram-clb
    EXPECT_TRUE(test_partition(fp::Tile::Index{13,2}, fp::Tile::Index{14,7}, "bram(13,2):clb(14,7)"));

    // clb-bram
    EXPECT_TRUE(test_partition(fp::Tile::Index{12,2}, fp::Tile::Index{13,2}, "clb(12,2):bram(13,2)"));

    // dsp-bram
    EXPECT_TRUE(test_partition(fp::Tile::Index{7,2}, fp::Tile::Index{13,2}, "dsp(7,2):bram(13,2)"));

    // bram-dsp
    EXPECT_TRUE(test_partition(fp::Tile::Index{13,2}, fp::Tile::Index{20,5}, "bram(13,2):dsp(20,5)"));

    // non rectangular selection case, where clb(7,4) is part of dsp block
    EXPECT_TRUE(test_partition(fp::Tile::Index{7,4}, fp::Tile::Index{8,7}, "clb(7,4):clb(8,7)"));

    // special case when topright match to start of dsp (starts at dsp(6,26))
    EXPECT_TRUE(test_partition(fp::Tile::Index{2,23}, fp::Tile::Index{6,26}, "clb(2,23):clb(6,26)"));
}

// Atom-netlist echo blif: ".subckt" carries the model name, and the real
// instance/atom name is in the preceding "# Subckt <N>: <name>" comment. The
// extracted atom names come from those comments, and model names (adder_carry,
// dffre) must NOT leak in.
TEST(SynthResourceExtractor, BlifSubcktNames)
{
    const std::string blif =
        "#Atom netlist generated by VPR\n"
        ".names $false\n"
        "\n"
        ".names count[0] count_$lut_A_1_Y[0]\n"
        "0 1\n"
        "\n"
        "# Subckt 25: count_adder_carry_p_cout[10]\n"
        ".subckt adder_carry \\\n"
        "    cin=count_adder_carry_p_cout[9] \\\n"
        "    p=count[9] \\\n"
        "    cout=count_adder_carry_p_cout[10]\n"
        "\n"
        "# Subckt 39: count[15]\n"
        ".subckt dffre \\\n"
        "    D=count_dffre_Q_D[15] \\\n"
        "    Q=count[15] \\\n"
        "    C=clk\n";

    fp::SynthResourceExtractor extractor;
    ASSERT_TRUE(extractor.parseAtomNamesFromBlifFileContent(blif));
    const auto& e = extractor.elements();

    // instance names taken from the "# Subckt N:" comment
    EXPECT_EQ(e.count("count_adder_carry_p_cout[10]"), 1u);
    EXPECT_EQ(e.count("count[15]"), 1u);
    // .names output (last token)
    EXPECT_EQ(e.count("$false"), 1u);
    EXPECT_EQ(e.count("count_$lut_A_1_Y[0]"), 1u);
    // model names must not be collected
    EXPECT_EQ(e.count("adder_carry"), 0u);
    EXPECT_EQ(e.count("dffre"), 0u);
}

// Fallback: a blif WITHOUT the "# Subckt <N>:" echo comments (hand-written,
// Yosys/ABC output, older VPR). With no comment to supply the instance name,
// the token right after ".subckt" (the model/instance name) is used instead, so
// atoms are not silently lost.
TEST(SynthResourceExtractor, BlifSubcktNamesFallbackNoComment)
{
    const std::string blif =
        ".names out_net\n"
        "\n"
        ".subckt my_adder \\\n"
        "    a=n1 \\\n"
        "    b=n2 \\\n"
        "    y=sum\n"
        "\n"
        ".subckt my_dff \\\n"
        "    D=d0 \\\n"
        "    Q=q0\n";

    fp::SynthResourceExtractor extractor;
    ASSERT_TRUE(extractor.parseAtomNamesFromBlifFileContent(blif));
    const auto& e = extractor.elements();

    // no comment present -> token right after ".subckt" is taken
    EXPECT_EQ(e.count("my_adder"), 1u);
    EXPECT_EQ(e.count("my_dff"), 1u);
    // .names output (last token)
    EXPECT_EQ(e.count("out_net"), 1u);
    // connection nets must not be collected from .subckt lines
    EXPECT_EQ(e.count("n1"), 0u);
    EXPECT_EQ(e.count("sum"), 0u);
}
