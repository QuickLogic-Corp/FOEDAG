#include <FloorPlanning/v2/DeviceGridDescriptor.h>

#include <FloorPlanning/v2/DeviceGrid.h>
#include <FloorPlanning/v2/QdcSerializer.h>
#include <FloorPlanning/v2/RtlInstanceModel.h>
#include <FloorPlanning/v2/Partition.h>
#include <FloorPlanning/v2/PackOverflow.h>
#include <FloorPlanning/v2/FloorplanChecker.h>
#include <FloorPlanning/v2/FloorplanningPaths.h>
#include <FloorPlanning/v2/FloorPlanningWidget.h>
#include <FloorPlanning/v2/DeviceGridWidget.h>
#include <FloorPlanning/v2/PartitionsListWidget.h>
#include <FloorPlanning/v2/SelectedResourcesWidget.h>
#include <FloorPlanning/v2/SynthResourceHierarchyWidget.h>

#include <QPoint>
#include <QApplication>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QSplitter>
#include <QToolBar>
#include <QToolButton>
#include <QMenu>
#include <QTabWidget>
#include <QTreeView>
#include <QWidgetAction>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QMouseEvent>
#include <QKeyEvent>
#include <QMessageBox>
#include <QTimer>
#include <QSignalSpy>

#include <atomic>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <random>
#include <set>
#include <thread>

#include "gtest/gtest.h"

fp_v2::DeviceGridDescriptorPtr descriptorFromJson(const std::string& deviceLayoutJson)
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

    fp_v2::DeviceGridDescriptorPtr descriptor =
        std::make_shared<fp_v2::DeviceGridDescriptor>(layoutPath);

    std::filesystem::remove(layoutPath);

    return descriptor;
}

fp_v2::DeviceGridDescriptorPtr genTestDescriptor()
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

std::string toString(const fp_v2::HierarhyElements& elements)
{
    std::string result;
    for (const auto& element: elements.data()) {
        if (!result.empty()) {
            result += ",";
        }
        // No ".*" for a non-leaf: the .qdc states RTL names, and the whole-instance form is
        // the plain path (see QdcSerializer::serialize()).
        result += element.path;
    }
    return result;
};

fp_v2::HierarhyElements genTestElements()
{
    fp_v2::HierarhyElements elements;
    elements.insert({fp_v2::HierarhyElement{"dut.tri.el0.sub2", true},
                      fp_v2::HierarhyElement{"dut.tri.el1", false},
                      fp_v2::HierarhyElement{"dut.tri.el2", true},
                      fp_v2::HierarhyElement{"top", false}});
    EXPECT_EQ("dut.tri.el0.sub2,dut.tri.el1,dut.tri.el2,top", toString(elements));
    return elements;
}

bool is_equal(const fp_v2::Region& a, const fp_v2::Region& b)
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

    const std::unordered_map<fp_v2::Tile::Index, fp_v2::TilePtr>& at = a.tiles();
    const std::unordered_map<fp_v2::Tile::Index, fp_v2::TilePtr>& bt = b.tiles();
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

bool is_equal(const fp_v2::Partition& a, const fp_v2::Partition& b)
{
    static auto regionsEqualByValue = [](const std::map<int, fp_v2::RegionPtr>& a,
                                         const std::map<int, fp_v2::RegionPtr>& b)->bool
    {
        if (a.size() != b.size()) {
            return false;
        }

        for (const auto& [keya, regiona]: a) {
            auto itb = b.find(keya);
            if (itb == b.end()) {
                return false;
            }

            const fp_v2::RegionPtr& regionb = itb->second;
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

std::optional<QPointF> findBottomLeftTilePoint(const fp_v2::DeviceGrid& device, const fp_v2::Tile::Index& idx)
{
    if (auto it = device.tiles().find(idx); it != device.tiles().end()) {
        const fp_v2::TilePtr& tile = it->second;
        return tile->rect().bottomLeft();
    }
    if (auto it = device.tileFragments().find(idx); it != device.tileFragments().end()) {
        return device.bottomLeftPoint(idx);
    }

    return std::nullopt;
}

std::optional<QPointF> findTopRightTilePoint(const fp_v2::DeviceGrid& device, const fp_v2::Tile::Index& idx)
{
    if (auto it = device.tiles().find(idx); it != device.tiles().end()) {
        const fp_v2::TilePtr& tile = it->second;
        return tile->rect().topRight();
    }
    if (auto it = device.tileFragments().find(idx); it != device.tileFragments().end()) {
        return device.topRightPoint(idx);
    }

    return std::nullopt;
}

bool test_partition(const fp_v2::Tile::Index& bottomLeftIndex, const fp_v2::Tile::Index& topRightIndex, const std::string& expectedRegionStr)
{
    std::cout << "testing " << expectedRegionStr << std::endl;

    fp_v2::DeviceGridDescriptorPtr descriptor = genTestDescriptor();

    fp_v2::DeviceGrid device(descriptor);

    // create region
    std::optional<QPointF> bottomLeftPointOpt = findBottomLeftTilePoint(device, bottomLeftIndex);
    std::optional<QPointF> topRightPointOpt = findTopRightTilePoint(device, topRightIndex);

    fp_v2::RegionPtr region = std::make_shared<fp_v2::Region>(device.context()->nextRegionId++, bottomLeftPointOpt.value(), topRightPointOpt.value());
    std::unordered_map<fp_v2::Tile::Index, fp_v2::TilePtr> tiles = device.findTiles(region->rect());
    region->setTiles(tiles);

    // create partition
    fp_v2::PartitionPtr partition = std::make_shared<fp_v2::Partition>(device.context(), "dummy");
    fp_v2::HierarhyElements elements = genTestElements();
    for (const auto& element: elements) {
        partition->addElement(element);
    }
    partition->addRegion(region);

    device.addPartition(partition);

    QTemporaryDir dir;
    const std::string path = dir.filePath(QString::fromStdString(expectedRegionStr + ".qdc")).toStdString();
    fp_v2::QdcSerializer qdc;
    qdc.save(device, path);

    fp_v2::DeviceGrid newDevice(descriptor);

    std::vector<std::string> lines = qdc.readCommands(path);
    qdc.load(newDevice, lines);

    if(2 != lines.size() || lines[0] != fp_v2::QdcSerializer::kVersionHeader) {
        return false;
    }
    std::string expectedLine = "set_region " + toString(elements) + " " + expectedRegionStr + " " + partition->name();
    if (expectedLine != lines[1]) {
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

TEST(FloorPlanning, resolvesFromDeviceLayoutJson)
{
    fp_v2::DeviceGridDescriptorPtr descriptor = genTestDescriptor();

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
TEST(FloorPlanning, missingKeyIsReported)
{
    fp_v2::DeviceGridDescriptorPtr descriptor = descriptorFromJson(R"({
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
TEST(FloorPlanning, emptyBlockSizeIsAcceptedWithoutColumns)
{
    fp_v2::DeviceGridDescriptorPtr descriptor = descriptorFromJson(R"({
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
TEST(FloorPlanning, oneBlockKindMayBeAbsent)
{
    fp_v2::DeviceGridDescriptorPtr descriptor = descriptorFromJson(R"({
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
    fp_v2::DeviceGrid device(descriptor);
    EXPECT_EQ(device.tile(fp_v2::Tile::Index{7, 2})->type(), fp_v2::Tile::Type::Dsp);
    EXPECT_EQ(device.tile(fp_v2::Tile::Index{13, 2})->type(), fp_v2::Tile::Type::Clb);
}

// The footprint is only optional because the block is absent. Columns without
// one would size every block in them wrong, so that stays reported.
TEST(FloorPlanning, emptyBlockSizeIsReportedWhenColumnsExist)
{
    fp_v2::DeviceGridDescriptorPtr descriptor = descriptorFromJson(R"({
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

TEST(FloorPlanning, saveLoadPartition)
{
    // clb
    EXPECT_TRUE(test_partition(fp_v2::Tile::Index{2,4}, fp_v2::Tile::Index{2,4}, "clb(2,4)"));
    // clb-clb
    EXPECT_TRUE(test_partition(fp_v2::Tile::Index{2,2}, fp_v2::Tile::Index{2,4}, "clb(2,2):clb(2,4)"));
    EXPECT_TRUE(test_partition(fp_v2::Tile::Index{2,4}, fp_v2::Tile::Index{4,4}, "clb(2,4):clb(4,4)"));
    // clb-dsp-clb
    EXPECT_TRUE(test_partition(fp_v2::Tile::Index{6,2}, fp_v2::Tile::Index{8,4}, "clb(6,2):clb(8,4)"));
    EXPECT_TRUE(test_partition(fp_v2::Tile::Index{6,3}, fp_v2::Tile::Index{9,5}, "clb(6,3):clb(9,5)"));
    // clb-bram-clb
    EXPECT_TRUE(test_partition(fp_v2::Tile::Index{12,2}, fp_v2::Tile::Index{14,8}, "clb(12,2):clb(14,8)"));
    EXPECT_TRUE(test_partition(fp_v2::Tile::Index{12,3}, fp_v2::Tile::Index{14,9}, "clb(12,3):clb(14,9)"));

    // dsp
    EXPECT_TRUE(test_partition(fp_v2::Tile::Index{7,2}, fp_v2::Tile::Index{7,2}, "dsp(7,2)"));
    // dsp-dsp
    EXPECT_TRUE(test_partition(fp_v2::Tile::Index{7,2}, fp_v2::Tile::Index{7,5}, "dsp(7,2):dsp(7,5)"));

    // bram
    EXPECT_TRUE(test_partition(fp_v2::Tile::Index{13,2}, fp_v2::Tile::Index{13,2}, "bram(13,2)"));
    // bram-bram
    EXPECT_TRUE(test_partition(fp_v2::Tile::Index{13,2}, fp_v2::Tile::Index{13,8}, "bram(13,2):bram(13,8)"));

    // dsp-clb
    EXPECT_TRUE(test_partition(fp_v2::Tile::Index{7,2}, fp_v2::Tile::Index{8,5}, "dsp(7,2):clb(8,5)"));

    // clb-dsp
    EXPECT_TRUE(test_partition(fp_v2::Tile::Index{6,2}, fp_v2::Tile::Index{7,2}, "clb(6,2):dsp(7,2)"));

    // bram-clb
    EXPECT_TRUE(test_partition(fp_v2::Tile::Index{13,2}, fp_v2::Tile::Index{14,7}, "bram(13,2):clb(14,7)"));

    // clb-bram
    EXPECT_TRUE(test_partition(fp_v2::Tile::Index{12,2}, fp_v2::Tile::Index{13,2}, "clb(12,2):bram(13,2)"));

    // dsp-bram
    EXPECT_TRUE(test_partition(fp_v2::Tile::Index{7,2}, fp_v2::Tile::Index{13,2}, "dsp(7,2):bram(13,2)"));

    // bram-dsp
    EXPECT_TRUE(test_partition(fp_v2::Tile::Index{13,2}, fp_v2::Tile::Index{20,5}, "bram(13,2):dsp(20,5)"));

    // non rectangular selection case, where clb(7,4) is part of dsp block
    EXPECT_TRUE(test_partition(fp_v2::Tile::Index{7,4}, fp_v2::Tile::Index{8,7}, "clb(7,4):clb(8,7)"));

    // special case when topright match to start of dsp (starts at dsp(6,26))
    EXPECT_TRUE(test_partition(fp_v2::Tile::Index{2,23}, fp_v2::Tile::Index{6,26}, "clb(2,23):clb(6,26)"));
}

// [aurora2#1725 stage P1] REQ-002: the .qdc carries RTL names, never post-synthesis ones.
// A regression guard, not a formality -- see QdcSerializer.cpp's own comment for the defect
// this prevents. Expansion belongs at emission time (REQ-003).
TEST(QdcSerializer, ResolvedVprNamesAreNeverWrittenToTheQdc)
{
    fp_v2::DeviceGridDescriptorPtr descriptor = genTestDescriptor();
    fp_v2::DeviceGrid device(descriptor);

    std::optional<QPointF> bl = findBottomLeftTilePoint(device, fp_v2::Tile::Index{2, 2});
    std::optional<QPointF> tr = findTopRightTilePoint(device, fp_v2::Tile::Index{4, 4});
    ASSERT_TRUE(bl.has_value());
    ASSERT_TRUE(tr.has_value());

    fp_v2::RegionPtr region = std::make_shared<fp_v2::Region>(device.context()->nextRegionId++, bl.value(), tr.value());
    region->setTiles(device.findTiles(region->rect()));

    fp_v2::PartitionPtr partition = std::make_shared<fp_v2::Partition>(device.context(), "p_rtl_only");
    partition->addRegion(region);

    // An element that HAS resolved VPR names -- the case that used to leak them into the file.
    partition->addElement(fp_v2::HierarhyElement{
        "i_mul_24", /*isLeaf=*/false,
        {"i_mul_24.fract_o_adder_carry_sumout_cout[20]",
         "i_mul_24.count_sdffre_Q_1_D"}});
    device.addPartition(partition);

    fp_v2::QdcSerializer qdc;
    const std::string content = qdc.serialize(device);

    EXPECT_NE(content.find("i_mul_24"), std::string::npos)
        << "the whole-instance RTL form must be written";
    EXPECT_EQ(content.find("fract_o_adder_carry_sumout_cout"), std::string::npos)
        << "a post-synthesis atom name reached the .qdc (REQ-002 violation)";
    EXPECT_EQ(content.find("count_sdffre_Q_1_D"), std::string::npos)
        << "a post-synthesis atom name reached the .qdc (REQ-002 violation)";
}

// [aurora2#1725 stage P1] REQ-002/REQ-003: a whole-instance selection is its RTL name.
//
// Reported on fft256: selecting dut.instPerm20009 -- an instance with 9 children, five of
// them optimised out by synthesis -- saved as "dut.instPerm20009.*". The suffix was written
// for any element whose tree row had children, so the file described the user's selection as
// a glob they had never typed, and did it at .qdc write time, where REQ-003 allows no
// post-synthesis-facing expansion at all.
TEST(QdcSerializer, AWholeInstanceIsWrittenAsItsRtlNameNotAGlob)
{
    fp_v2::DeviceGridDescriptorPtr descriptor = genTestDescriptor();
    fp_v2::DeviceGrid device(descriptor);

    std::optional<QPointF> bl = findBottomLeftTilePoint(device, fp_v2::Tile::Index{2, 2});
    std::optional<QPointF> tr = findTopRightTilePoint(device, fp_v2::Tile::Index{4, 4});
    ASSERT_TRUE(bl.has_value());
    ASSERT_TRUE(tr.has_value());

    fp_v2::RegionPtr region = std::make_shared<fp_v2::Region>(device.context()->nextRegionId++, bl.value(), tr.value());
    region->setTiles(device.findTiles(region->rect()));

    fp_v2::PartitionPtr partition = std::make_shared<fp_v2::Partition>(device.context(), "p1");
    partition->addRegion(region);
    // isLeaf=false is the whole-subtree selection -- the case that used to grow a suffix.
    partition->addElement(fp_v2::HierarhyElement{"dut.instPerm20009", /*isLeaf=*/false});
    device.addPartition(partition);

    fp_v2::QdcSerializer qdc;
    const std::string content = qdc.serialize(device);

    EXPECT_EQ(content.find("dut.instPerm20009.*"), std::string::npos)
        << "a wildcard was manufactured at .qdc write time (REQ-003 violation)";
    EXPECT_NE(content.find("dut.instPerm20009"), std::string::npos)
        << "the RTL name itself must still be written";
}

// The older form has to keep working: every build before stage P1 wrote it, and the
// floorplanning testcases are hand-written with it. It loads as the RTL name it stands for,
// so re-saving the project normalises the file rather than preserving two spellings of one
// constraint.
TEST(QdcSerializer, ALegacyWildcardLoadsAsTheRtlNameAndIsNormalisedOnSave)
{
    fp_v2::DeviceGridDescriptorPtr descriptor = genTestDescriptor();
    fp_v2::DeviceGrid device(descriptor);

    fp_v2::QdcSerializer qdc;
    const std::vector<std::string> lines{
        "set_region dut.instPerm20009.* clb(2,2):clb(4,4) p1"};
    qdc.load(device, lines);

    ASSERT_EQ(1u, device.partitions().size());
    const fp_v2::PartitionPtr& loaded = device.partitions().at(0);
    EXPECT_TRUE(loaded->elements().contains("dut.instPerm20009"))
        << "the suffix belongs to the file format, not to the instance path";
    EXPECT_FALSE(loaded->elements().contains("dut.instPerm20009.*"));

    const std::string content = qdc.serialize(device);
    EXPECT_EQ(content.find("dut.instPerm20009.*"), std::string::npos)
        << "saving must not write the legacy form back";
    EXPECT_NE(content.find("dut.instPerm20009"), std::string::npos);
}

// A pattern is kept as written. Stripping its ".*" like a plain instance's would save
// "cluster[*]", which the flow turns into ^cluster\[\d+\]$ and which matches no atom.
TEST(QdcSerializer, APatternIsKeptAsWrittenThroughASave)
{
    fp_v2::DeviceGrid device(genTestDescriptor());
    fp_v2::QdcSerializer qdc;
    qdc.load(device, std::vector<std::string>{"set_region cluster[*].* clb(2,2):clb(4,4) p1"});

    ASSERT_EQ(1u, device.partitions().size());
    EXPECT_TRUE(device.partitions().at(0)->elements().contains("cluster[*].*"));
    EXPECT_NE(qdc.serialize(device).find("cluster[*].*"), std::string::npos);
}

TEST(ElementPattern, MatchesTheInstancesTheFlowWould)
{
    EXPECT_TRUE(fp_v2::isElementPattern("cluster[*].*"));
    EXPECT_TRUE(fp_v2::isElementPattern("clust*[0].*"));
    EXPECT_FALSE(fp_v2::isElementPattern("dut.i_a"));

    // [*] is any index; the trailing ".*" covers the subtree.
    EXPECT_TRUE(fp_v2::elementPatternCovers("cluster[*].*", "cluster[0]"));
    EXPECT_TRUE(fp_v2::elementPatternCovers("cluster[*].*", "cluster[12].clb"));
    EXPECT_FALSE(fp_v2::elementPatternCovers("cluster[*].*", "cluster_b[0]"));
    EXPECT_FALSE(fp_v2::elementPatternCovers("cluster[*].*", "cluster"));

    // A bare * is any text.
    EXPECT_TRUE(fp_v2::elementPatternCovers("clust*[0].*", "cluster[0].clb"));
    EXPECT_FALSE(fp_v2::elementPatternCovers("clust*[0].*", "cluster[1].clb"));
}

TEST(ElementPattern, TwoThreadsCanFillThePatternCacheAtOnce)
{
    // The batch checker runs on the compile thread while the panel runs on the GUI thread.
    std::atomic<int> wrong{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&wrong] {
            for (int i = 0; i < 300; ++i) {
                const std::string pattern = "u" + std::to_string(i) + "_*";
                if (!fp_v2::elementPatternMatches(pattern, "u" + std::to_string(i) + "_a") ||
                    fp_v2::elementPatternMatches(pattern, "v_a")) {
                    ++wrong;
                }
            }
        });
    }
    for (std::thread& thread : threads) {
        thread.join();
    }
    EXPECT_EQ(wrong, 0);
}

TEST(ElementPattern, CollectsTheAtomsOfEveryInstanceItMatches)
{
    const fp_v2::AtomNameMap atomNames{
        {"cluster[0].clb", {"cluster[0].clb.q"}},
        {"cluster[1].clb", {"cluster[1].clb.q"}},
        {"other", {"other.q"}},
    };
    EXPECT_EQ(fp_v2::atomNamesFor(atomNames, "cluster[*].*"),
              (std::set<std::string>{"cluster[0].clb.q", "cluster[1].clb.q"}));
}

// ---------------------------------------------------------------------------
// [aurora2#1725 stage P0b/P1] RtlInstanceModel -- the RTL instance tree the panel shows.
// ---------------------------------------------------------------------------
namespace {

std::filesystem::path writeTempJson(const std::filesystem::path& dir,
                                    const std::string& name,
                                    const std::string& content)
{
    std::filesystem::create_directories(dir);
    const std::filesystem::path path = dir / name;
    std::ofstream stream(path);
    stream << content;
    return path;
}

// The owner table synthesis writes (schema version 2): the tree before flatten, and the
// atoms each instance owns. i_serial_mul was deleted by synthesis, so it owns nothing.
const char* kOwnerTableJson = R"JSON({
  "schema_version": 2,
  "netlist_sha256": "abc123",
  "front_end": "yosys",
  "top": "fpu_single",
  "instances": [
    {"path": ["i_mul_24"], "module": "mul_24"},
    {"path": ["i_serial_mul"], "module": "serial_mul"},
    {"path": ["i_mul_24", "i_inner"], "module": "inner"}
  ],
  "atoms": [
    {"name": "$false", "type": "$const", "owners": [[]], "rule": "top"},
    {"name": "glue_$lut_Y", "type": "$lut", "owners": [[]], "rule": "top"},
    {"name": "i_mul_24.p_sdffre_Q", "type": "sdffre", "owners": [["i_mul_24"]], "rule": "recorded"},
    {"name": "out_net", "type": "$lut", "owners": [["i_mul_24"]], "rule": "inferred_fanout"},
    {"name": "i_mul_24.i_inner.m", "type": "QL_DSP4_MULT", "owners": [["i_mul_24", "i_inner"]], "rule": "recorded"}
  ]
})JSON";

fp_v2::OwnerTable loadTable(const std::string& dirName, const std::string& content)
{
    const auto path = writeTempJson(std::filesystem::temp_directory_path() / dirName,
                                    "atomsets.json", content);
    fp_v2::OwnerTable table;
    std::string error;
    EXPECT_TRUE(fp_v2::loadOwnerTable(path, table, error)) << error;
    return table;
}

const char* kValidationJson = R"JSON({
  "netlist_sha256": "abc123",
  "instances": {
    "i_mul_24":     { "verdict": "complete", "atom_count": 536, "checks": {},
                      "notes": ["1 cell named under i_other is placed here, as Yosys's scope record (scopename) says"] },
    "i_serial_mul": { "verdict": "deleted", "atom_count": 0,
                      "reason": "no atoms in the netlist; synthesis reported 'Deleting now unused module serial_mul_default'" },
    "i_mul_24.i_inner": { "verdict": "partial", "atom_count": 12,
                          "warnings": ["Unnamed-cell check not run: no instance list to compare against",
                                       "1 net(s) whose hierarchy name (hdlname) says another instance"] }
  }
})JSON";

}  // namespace

TEST(OwnerTable, AMissingOrForeignTableFailsWithAMessage)
{
    const auto dir = std::filesystem::temp_directory_path() / "fp_owner_table_bad";
    fp_v2::OwnerTable table;
    std::string error;
    EXPECT_FALSE(fp_v2::loadOwnerTable(dir / "absent.json", table, error));
    EXPECT_NE(error.find("run synthesis"), std::string::npos) << error;

    const auto v1 = writeTempJson(dir, "v1.json", R"({"atomsets": {}})");
    EXPECT_FALSE(fp_v2::loadOwnerTable(v1, table, error));
    EXPECT_NE(error.find("schema version 2"), std::string::npos) << error;

    const auto noHash = writeTempJson(dir, "nohash.json", R"({"schema_version": 2})");
    EXPECT_FALSE(fp_v2::loadOwnerTable(noHash, table, error));
    EXPECT_NE(error.find("netlist_sha256"), std::string::npos) << error;

    const auto bad = writeTempJson(dir, "bad.json", "{ this is not json ");
    EXPECT_FALSE(fp_v2::loadOwnerTable(bad, table, error));
    EXPECT_NE(error.find("valid JSON"), std::string::npos) << error;
}

TEST(OwnerTable, AtomsAreListedForTheirOwnerAndEveryAncestor)
{
    const fp_v2::OwnerTable table = loadTable("fp_owner_table_ok", kOwnerTableJson);
    EXPECT_EQ(table.top, "fpu_single");
    EXPECT_EQ(table.netlistSha256, "abc123");
    EXPECT_EQ(table.instances,
              (std::vector<std::string>{"i_mul_24", "i_mul_24.i_inner", "i_serial_mul"}));

    EXPECT_EQ(table.atomNames.at("i_mul_24").size(), 3u);
    EXPECT_EQ(table.atomNames.at("i_mul_24.i_inner"),
              (std::vector<std::string>{"i_mul_24.i_inner.m"}));
    EXPECT_EQ(table.atomNames.at("fpu_single").size(), 4u) << "the top holds every atom";
    EXPECT_EQ(table.atomNames.count("i_serial_mul"), 0u);

    EXPECT_EQ(table.atomResources.at("i_mul_24").at("$lut"), 1);
    EXPECT_EQ(table.atomTypes.at("i_mul_24.i_inner.m"), "QL_DSP4_MULT");
    EXPECT_EQ(table.atomTypes.count("$false"), 0u) << "constants are not resources";

    EXPECT_EQ(table.ownAtomCounts.at("i_mul_24"), 2);
    EXPECT_EQ(table.ownAtomCounts.at("i_mul_24.i_inner"), 1);
}

TEST(RtlInstanceModel, TheTreeIsTheTopWithTheInstancesNestedByDottedPath)
{
    fp_v2::RtlInstanceModel model;
    model.load(loadTable("fp_rtlmodel_ok", kOwnerTableJson));
    EXPECT_EQ(model.top(), "fpu_single");
    EXPECT_EQ(model.topInstance(), "fpu_single");
    EXPECT_EQ(model.size(), 4u);

    const fp_v2::RtlInstance* parent = model.find("i_mul_24");
    ASSERT_NE(parent, nullptr);
    EXPECT_FALSE(parent->isLeaf);
    EXPECT_EQ(parent->children, (std::vector<std::string>{"i_mul_24.i_inner"}));
    ASSERT_NE(model.find("i_serial_mul"), nullptr) << "a deleted instance stays in the tree";
}

TEST(RtlInstanceModel, ASingleModuleDesignIsTheTopAlone)
{
    fp_v2::RtlInstanceModel model;
    model.load(loadTable("fp_rtlmodel_flat", R"({"schema_version": 2, "netlist_sha256": "a",
        "top": "counter", "instances": [],
        "atoms": [{"name": "q", "type": "sdffre", "owners": [[]], "rule": "top"}]})"));
    EXPECT_EQ(model.size(), 1u);
    EXPECT_EQ(model.topInstance(), "counter");
}

// [aurora2#1725 stage P1] The tree's SHAPE, which must not follow from its PATHS.
//
// The top module is the root and everything hangs under it, so a hierarchical design is not
// drawn differently from a flat one. But an instance's path stays unprefixed -- "core", never
// "top.core" -- because that string is matched against netlist atom names, partitions and the
// .qdc, and flatten writes no top prefix into any of them.
namespace {

// Mirrors kRtlPathRole in SynthResourceHierarchyWidget.cpp. Kept in step by the assertions
// below: if the constant there moves, the path checks fail rather than silently pass on an
// unset role.
constexpr int kRtlPathRoleForTest = Qt::UserRole + 104;
// Mirrors kVprDisplayRowRole there: marks a row that lists one atom, not an instance.
constexpr int kAtomRowRoleForTest = Qt::UserRole + 100;

QStandardItem* childNamed(QStandardItem* parent, const QString& text)
{
    for (int row = 0; row < parent->rowCount(); ++row) {
        QStandardItem* child = parent->child(row, 0);
        if (child && child->text() == text) return child;
    }
    return nullptr;
}

}  // namespace

TEST(SynthResourceHierarchyTree, TopModuleIsTheRootAndChildrenKeepUnprefixedPaths)
{
    fp_v2::SynthResourceHierarchyWidget widget;
    widget.setTopInstance("top");
    widget.build(fp_v2::NaturalStringSet{"top", "core", "core.u_mem", "core.u_mul0"});

    auto* model = widget.findChild<QStandardItemModel*>();
    ASSERT_NE(model, nullptr);
    QStandardItem* invisible = model->invisibleRootItem();

    // Exactly one root row, and it is the top module -- not the top sitting BESIDE "core".
    ASSERT_EQ(invisible->rowCount(), 1);
    QStandardItem* topItem = invisible->child(0, 0);
    ASSERT_NE(topItem, nullptr);
    EXPECT_EQ(topItem->text(), QString("top"));

    // "core" hangs under it rather than beside it.
    QStandardItem* coreItem = childNamed(topItem, "core");
    ASSERT_NE(coreItem, nullptr) << "core must be nested under the top module";
    EXPECT_NE(childNamed(coreItem, "u_mem"), nullptr);
    EXPECT_NE(childNamed(coreItem, "u_mul0"), nullptr);

    // The load-bearing part: nesting must NOT have renamed anything. A path rebuilt by
    // walking the tree would read "top.core" / "top.core.u_mem", which matches no atom, no
    // partition and no .qdc line.
    EXPECT_EQ(topItem->data(kRtlPathRoleForTest).toString(), QString("top"));
    EXPECT_EQ(coreItem->data(kRtlPathRoleForTest).toString(), QString("core"));
    EXPECT_EQ(childNamed(coreItem, "u_mem")->data(kRtlPathRoleForTest).toString(),
              QString("core.u_mem"));
}

TEST(SynthResourceHierarchyTree, AParentListsTheAtomsNoChildHolds)
{
    // aurora2#2376: block_inst holds a LUT of its own beside its FIFO_INST child. The
    // resources table counts that LUT, so the tree has to show a row for it too.
    fp_v2::SynthResourceHierarchyWidget widget;
    widget.setTopInstance("top");
    widget.setAtomNames({
        {"block_inst", {"block_inst.Async_Flush_$lut_Y", "block_inst.FIFO_INST.U1"}},
        {"block_inst.FIFO_INST", {"block_inst.FIFO_INST.U1"}},
    });
    widget.build(fp_v2::NaturalStringSet{"top", "block_inst", "block_inst.FIFO_INST"});
    widget.setAtomListVisible(true);  // atom rows are built only when shown

    auto* model = widget.findChild<QStandardItemModel*>();
    ASSERT_NE(model, nullptr);
    QStandardItem* blockItem = childNamed(model->invisibleRootItem()->child(0, 0), "block_inst");
    ASSERT_NE(blockItem, nullptr);

    QStringList atomRows;
    for (int row = 0; row < blockItem->rowCount(); ++row) {
        if (blockItem->child(row, 0)->data(kAtomRowRoleForTest).toBool()) {
            atomRows << blockItem->child(row, 1)->text();
        }
    }
    EXPECT_EQ(atomRows, QStringList{"block_inst.Async_Flush_$lut_Y"});
    EXPECT_NE(childNamed(blockItem, "FIFO_INST"), nullptr);
}

TEST(SynthResourceHierarchyTree, AnAtomRowNamesTheInstanceItBelongsTo)
{
    // A parent's own atoms come after its children, so with the last child expanded they
    // read as that child's. Each atom row names its owner, greyed, with the full path.
    fp_v2::SynthResourceHierarchyWidget widget;
    widget.setTopInstance("top");
    widget.setAtomNames({
        {"core", {"core.sel", "core.prod0[0]", "core.prod0[1]"}},
        {"core.u_mul0", {"core.prod0[0]", "core.prod0[1]"}},
    });
    widget.build(fp_v2::NaturalStringSet{"top", "core", "core.u_mul0"});
    widget.setAtomListVisible(true);  // atom rows are built only when shown

    auto* model = widget.findChild<QStandardItemModel*>();
    ASSERT_NE(model, nullptr);
    QStandardItem* coreItem = childNamed(model->invisibleRootItem()->child(0, 0), "core");
    ASSERT_NE(coreItem, nullptr);
    QStandardItem* mulItem = childNamed(coreItem, "u_mul0");
    ASSERT_NE(mulItem, nullptr);

    const auto expectOwner = [](QStandardItem* parent, const QString& name,
                                const QString& path) {
        int atomRows = 0;
        for (int row = 0; row < parent->rowCount(); ++row) {
            QStandardItem* cell = parent->child(row, 0);
            if (!cell->data(kAtomRowRoleForTest).toBool()) continue;
            ++atomRows;
            EXPECT_EQ(cell->text(), name);
            EXPECT_EQ(cell->toolTip(), path);
            EXPECT_TRUE(cell->font().italic());
            EXPECT_NE(cell->foreground().style(), Qt::NoBrush);
        }
        EXPECT_GT(atomRows, 0) << path.toStdString();
    };
    expectOwner(coreItem, "core", "core");
    expectOwner(mulItem, "u_mul0", "core.u_mul0");
}

TEST(SynthResourceHierarchyTree, RtlNamesCannotBeEdited)
{
    // A row's text is an RTL path; renaming it in the panel would point at no instance.
    fp_v2::SynthResourceHierarchyWidget widget;
    widget.build(fp_v2::NaturalStringSet{"dut", "dut.memSys"});

    auto* view = widget.findChild<QTreeView*>();
    ASSERT_NE(view, nullptr);
    EXPECT_EQ(view->editTriggers(), QAbstractItemView::NoEditTriggers);
}

namespace {

QStandardItem* itemWithPath(QStandardItem* parent, const QString& path)
{
    for (int row = 0; row < parent->rowCount(); ++row) {
        QStandardItem* child = parent->child(row, 0);
        if (!child) continue;
        if (child->data(kRtlPathRoleForTest).toString() == path) return child;
        if (QStandardItem* found = itemWithPath(child, path)) return found;
    }
    return nullptr;
}

struct PatternTree {
    fp_v2::SynthResourceHierarchyWidget widget;
    fp_v2::PartitionPtr partition =
        std::make_shared<fp_v2::Partition>(std::make_shared<fp_v2::FloorplanContext>(), "p");
    QStandardItem* root = nullptr;

    PatternTree()
    {
        widget.setTopInstance("top");
        widget.setAtomNames({
            {"cluster[0].clb", {"cluster[0].clb.q"}},
            {"cluster[1].clb", {"cluster[1].clb.q"}},
            {"other", {"other.q"}},
            {"spare", {"spare.q"}},
        });
        widget.build(fp_v2::NaturalStringSet{"top", "cluster[0].clb", "cluster[1].clb", "other",
                                          "spare"});
        partition->addElement(fp_v2::HierarhyElement{"cluster[*].*", false});
        widget.onPartitionsChanged({{0, partition}});
        widget.selectPartition(partition);
        root = widget.findChild<QStandardItemModel*>()->invisibleRootItem();
    }
};

}  // namespace

namespace {

struct FindAtomTree {
    fp_v2::SynthResourceHierarchyWidget widget;
    QLineEdit* find = nullptr;
    QTreeView* view = nullptr;

    FindAtomTree() {
        widget.setTopInstance("top");
        widget.setAtomNames({
            {"core", {"core.sel", "core.prod0[0]", "core.prod0[1]", "core.mem_dout[0]"}},
            {"core.u_mul0", {"core.prod0[0]", "core.prod0[1]"}},
            {"core.u_mem", {"core.mem_dout[0]"}},
        });
        widget.build(fp_v2::NaturalStringSet{"top", "core", "core.u_mul0", "core.u_mem"});
        widget.setAtomListVisible(true);
        find = widget.findChild<QLineEdit*>("findAtom");
        view = widget.findChild<QTreeView*>();
    }

    void search(const QString& text) {
        find->setText(text);
        emit find->returnPressed();
    }

    QString currentPath() const {
        return view->currentIndex().siblingAtColumn(0).data(kRtlPathRoleForTest).toString();
    }

    QStandardItem* item(const QString& path) const {
        auto* model = widget.findChild<QStandardItemModel*>();
        return itemWithPath(model->invisibleRootItem(), path);
    }

    bool hidden(QStandardItem* row) const {
        const QModelIndex parent = row->parent() ? row->parent()->index() : QModelIndex();
        return view->isRowHidden(row->row(), parent);
    }

    QStringList visibleAtomRows(const QString& path) const {
        QStringList atoms;
        QStandardItem* parent = item(path);
        for (int row = 0; row < parent->rowCount(); ++row) {
            if (parent->child(row, 0)->data(kAtomRowRoleForTest).toBool() &&
                !view->isRowHidden(row, parent->index())) {
                atoms << parent->child(row, 1)->text();
            }
        }
        return atoms;
    }

    QStringList selectedAtoms() const {
        QStringList atoms;
        for (const QModelIndex& row : view->selectionModel()->selectedRows(1)) {
            atoms << row.data().toString();
        }
        return atoms;
    }
};

}  // namespace

TEST(SynthResourceHierarchyTree, FindAtomSelectsTheInstanceThatHoldsIt)
{
    FindAtomTree tree;
    ASSERT_NE(tree.find, nullptr);

    tree.search("prod0[1]");
    EXPECT_EQ(tree.currentPath(), QString("core.u_mul0"));
    EXPECT_TRUE(tree.selectedAtoms().contains("core.prod0[1]"));
    EXPECT_TRUE(tree.view->isExpanded(tree.view->currentIndex()));
}

TEST(SynthResourceHierarchyTree, FindAtomMatchesALeafWithOneAtom)
{
    FindAtomTree tree;
    tree.search("MEM_DOUT");
    EXPECT_EQ(tree.currentPath(), QString("core.u_mem"));
}

TEST(SynthResourceHierarchyTree, FindAtomAgainMovesToTheNextMatch)
{
    FindAtomTree tree;
    tree.search("prod0");
    EXPECT_TRUE(tree.selectedAtoms().contains("core.prod0[0]"));
    tree.search("prod0");
    EXPECT_TRUE(tree.selectedAtoms().contains("core.prod0[1]"));
    tree.search("prod0");
    EXPECT_TRUE(tree.selectedAtoms().contains("core.prod0[0]"));
}

TEST(SynthResourceHierarchyTree, FindAtomFiltersToTheInstancesHoldingAMatch)
{
    FindAtomTree tree;
    tree.find->setText("prod0");

    EXPECT_FALSE(tree.hidden(tree.item("core")));
    EXPECT_FALSE(tree.hidden(tree.item("core.u_mul0")));
    EXPECT_TRUE(tree.hidden(tree.item("core.u_mem")));
    EXPECT_TRUE(tree.view->isExpanded(tree.item("core.u_mul0")->index()));
    EXPECT_EQ(tree.visibleAtomRows("core.u_mul0"),
              (QStringList{"core.prod0[0]", "core.prod0[1]"}));
    EXPECT_EQ(tree.visibleAtomRows("core"), QStringList{});

    tree.find->setText("prod0[1]");
    EXPECT_EQ(tree.visibleAtomRows("core.u_mul0"), QStringList{"core.prod0[1]"});
}

TEST(SynthResourceHierarchyTree, ClearingFindAtomShowsEveryInstanceAgain)
{
    FindAtomTree tree;
    tree.find->setText("prod0");
    tree.find->clear();

    EXPECT_FALSE(tree.hidden(tree.item("core.u_mem")));
    EXPECT_EQ(tree.visibleAtomRows("core"), QStringList{"core.sel"});
}

TEST(SynthResourceHierarchyTree, FindAtomFilterSurvivesTheAtomListBeingReapplied)
{
    // build() re-applies setAtomListVisible(true), which would show every atom row again.
    FindAtomTree tree;
    tree.find->setText("prod0[1]");
    tree.widget.setAtomListVisible(true);

    EXPECT_TRUE(tree.hidden(tree.item("core.u_mem")));
    EXPECT_EQ(tree.visibleAtomRows("core.u_mul0"), QStringList{"core.prod0[1]"});
}

TEST(SynthResourceHierarchyTree, HidingTheAtomListClearsFindAtom)
{
    FindAtomTree tree;
    tree.find->setText("prod0");
    tree.widget.setAtomListVisible(false);

    EXPECT_TRUE(tree.find->text().isEmpty());
    EXPECT_FALSE(tree.hidden(tree.item("core.u_mem")));
}

TEST(SynthResourceHierarchyTree, AtomRowsAreBuiltOnlyOnceTheAtomListIsShown)
{
    // A debug view, and costly on a large design: nothing is built while it is hidden.
    fp_v2::SynthResourceHierarchyWidget widget;
    widget.setTopInstance("top");
    widget.setAtomNames({{"core", {"core.prod0[0]", "core.prod0[1]"}},
                         {"core.u_mul0", {"core.prod0[0]", "core.prod0[1]"}}});
    widget.build(fp_v2::NaturalStringSet{"top", "core", "core.u_mul0"});
    QStandardItem* leaf = itemWithPath(
        widget.findChild<QStandardItemModel*>()->invisibleRootItem(), "core.u_mul0");
    ASSERT_NE(leaf, nullptr);
    auto atomRows = [leaf]() {
        int count = 0;
        for (int row = 0; row < leaf->rowCount(); ++row) {
            count += leaf->child(row, 0)->data(kAtomRowRoleForTest).toBool() ? 1 : 0;
        }
        return count;
    };
    EXPECT_EQ(atomRows(), 0);

    widget.setAtomListVisible(true);
    EXPECT_EQ(atomRows(), 2);
    widget.setAtomListVisible(false);
    widget.setAtomListVisible(true);
    EXPECT_EQ(atomRows(), 2) << "built once, not again on every toggle";
}

TEST(SynthResourceHierarchyTree, FindAtomShowsOnlyWithTheAtomList)
{
    FindAtomTree tree;
    EXPECT_FALSE(tree.find->isHidden());
    tree.widget.setAtomListVisible(false);
    EXPECT_TRUE(tree.find->isHidden());
}

TEST(SynthResourceHierarchyTree, APatternPartitionTicksTheRowsItMatches)
{
    PatternTree tree;
    ASSERT_NE(itemWithPath(tree.root, "cluster[0].clb"), nullptr);
    EXPECT_EQ(itemWithPath(tree.root, "cluster[0].clb")->checkState(), Qt::Checked);
    EXPECT_EQ(itemWithPath(tree.root, "cluster[1].clb")->checkState(), Qt::Checked);
    EXPECT_EQ(itemWithPath(tree.root, "other")->checkState(), Qt::Unchecked);

    // Its atoms are the matched instances', so the tile counts are real.
    const fp_v2::HierarhyElement& element = *tree.partition->elements().begin();
    EXPECT_EQ(element.vprNames,
              (std::set<std::string>{"cluster[0].clb.q", "cluster[1].clb.q"}));
}

TEST(SynthResourceHierarchyTree, AnUnrelatedTickKeepsThePattern)
{
    // Instances a later synthesis adds under cluster[*] must still fall inside the partition.
    PatternTree tree;
    QStandardItem* other = itemWithPath(tree.root, "other");
    ASSERT_NE(other, nullptr);
    other->setCheckState(Qt::Checked);

    const fp_v2::HierarhyElements& elements = tree.partition->elements();
    EXPECT_TRUE(elements.contains("cluster[*].*"));
    EXPECT_TRUE(elements.contains("other"));
    EXPECT_EQ(elements.size(), 2u) << "no row the pattern covers is listed on its own";
    std::set<std::string> atoms;
    for (const fp_v2::HierarhyElement& element: elements) {
        atoms.insert(element.vprNames.begin(), element.vprNames.end());
    }
    EXPECT_EQ(atoms,
              (std::set<std::string>{"cluster[0].clb.q", "cluster[1].clb.q", "other.q"}));
}

TEST(SynthResourceHierarchyTree, UntickingACoveredRowExpandsThePattern)
{
    PatternTree tree;
    QStandardItem* first = itemWithPath(tree.root, "cluster[0].clb");
    ASSERT_NE(first, nullptr);
    first->setCheckState(Qt::Unchecked);

    const fp_v2::HierarhyElements& elements = tree.partition->elements();
    EXPECT_FALSE(elements.contains("cluster[*].*"));
    std::set<std::string> atoms;
    for (const fp_v2::HierarhyElement& element: elements) {
        atoms.insert(element.vprNames.begin(), element.vprNames.end());
    }
    EXPECT_EQ(atoms, (std::set<std::string>{"cluster[1].clb.q"}));
}

TEST(SynthResourceHierarchyTree, FlatDesignShowsTheTopAsItsOnlyRow)
{
    // The case the whole feature exists for, and the reason the tree is rooted at all: a
    // single-module design must read the same way as a hierarchical one, just with nothing
    // beneath the root.
    fp_v2::SynthResourceHierarchyWidget widget;
    widget.setTopInstance("flat_top");
    widget.build(fp_v2::NaturalStringSet{"flat_top"});

    auto* model = widget.findChild<QStandardItemModel*>();
    ASSERT_NE(model, nullptr);
    ASSERT_EQ(model->invisibleRootItem()->rowCount(), 1);
    EXPECT_EQ(model->invisibleRootItem()->child(0, 0)->text(), QString("flat_top"));
}

TEST(SynthResourceHierarchyTree, NoTopInstanceLeavesTheTreeUnrooted)
{
    // No top given. Inventing a root would put a name in the tree that no instance backs,
    // so the flat-roots shape is kept instead.
    fp_v2::SynthResourceHierarchyWidget widget;
    widget.setTopInstance("");
    widget.build(fp_v2::NaturalStringSet{"dut", "dut.memSys"});

    auto* model = widget.findChild<QStandardItemModel*>();
    ASSERT_NE(model, nullptr);
    ASSERT_EQ(model->invisibleRootItem()->rowCount(), 1);
    EXPECT_EQ(model->invisibleRootItem()->child(0, 0)->text(), QString("dut"));
}

TEST(SynthResourceHierarchyTree, ATopNotInTheElementSetDoesNotBecomeAPhantomRow)
{
    // Rooting at a name the element set does not contain would add a row no instance backs.
    fp_v2::SynthResourceHierarchyWidget widget;
    widget.setTopInstance("not_present");
    widget.build(fp_v2::NaturalStringSet{"dut", "dut.memSys"});

    auto* model = widget.findChild<QStandardItemModel*>();
    ASSERT_NE(model, nullptr);
    ASSERT_EQ(model->invisibleRootItem()->rowCount(), 1);
    EXPECT_EQ(model->invisibleRootItem()->child(0, 0)->text(), QString("dut"));
}

TEST(RtlInstanceModel, StatusIsUnknownUntilVerdictsAreMerged)
{
    // Absence of a verdict must never read as usable.
    const auto dir = std::filesystem::temp_directory_path() / "fp_rtlmodel_nostatus";
    fp_v2::RtlInstanceModel model;
    model.load(loadTable("fp_rtlmodel_nostatus_table", kOwnerTableJson));
    for (const fp_v2::RtlInstance& instance : model.instances()) {
        EXPECT_EQ(instance.status, "unknown");
        EXPECT_FALSE(instance.constrainable());
    }
}

TEST(RtlInstanceModel, MergedVerdictsDriveWhatThePanelCanShow)
{
    const auto dir = std::filesystem::temp_directory_path() / "fp_rtlmodel_verdicts";
    const auto verdicts = writeTempJson(dir, "validation.json", kValidationJson);

    fp_v2::RtlInstanceModel model;
    model.load(loadTable("fp_rtlmodel_verdicts_table", kOwnerTableJson));
    ASSERT_TRUE(model.mergeVerdicts(verdicts)) << model.error();

    const fp_v2::RtlInstance* complete = model.find("i_mul_24");
    ASSERT_NE(complete, nullptr);
    EXPECT_EQ(complete->status, "complete");
    EXPECT_EQ(complete->atomCount, 536);
    EXPECT_TRUE(complete->constrainable());

    // A deleted instance stays in the tree so it can be greyed out, and carries the cause.
    const fp_v2::RtlInstance* deleted = model.find("i_serial_mul");
    ASSERT_NE(deleted, nullptr);
    EXPECT_TRUE(deleted->deleted());
    EXPECT_FALSE(deleted->constrainable());
    EXPECT_NE(deleted->statusReason.find("Deleting now unused module"), std::string::npos);

    // A partial instance is still constrainable, but the reason shown must be the real check
    // failure, not the "not run" bookkeeping note.
    const fp_v2::RtlInstance* partial = model.find("i_mul_24.i_inner");
    ASSERT_NE(partial, nullptr);
    EXPECT_TRUE(partial->partial());
    EXPECT_TRUE(partial->constrainable());
    EXPECT_NE(partial->statusReason.find("hdlname"), std::string::npos);
    EXPECT_EQ(partial->statusReason.find("not run"), std::string::npos);

    // A cell P3 moved by scopename is a note on a complete row, not a failed check.
    EXPECT_EQ(complete->notes, (std::vector<std::string>{"1 cell named under i_other is placed here, as Yosys's scope record (scopename) says"}));
}

TEST(RtlInstanceModel, TheInferredShareOfAnInstanceIsANote)
{
    // REQ-008: how much of an instance the owner rule inferred rather than recorded.
    const auto dir = std::filesystem::temp_directory_path() / "fp_rtlmodel_inferred";
    const auto verdicts = writeTempJson(dir, "validation.json", R"({"instances": {
        "i_mul_24": {"verdict": "complete", "atom_count": 3, "recorded": 2, "inferred": 1},
        "i_mul_24.i_inner": {"verdict": "complete", "atom_count": 1, "recorded": 1, "inferred": 0}}})");
    fp_v2::RtlInstanceModel model;
    model.load(loadTable("fp_rtlmodel_inferred_table", kOwnerTableJson));
    ASSERT_TRUE(model.mergeVerdicts(verdicts)) << model.error();
    EXPECT_EQ(model.find("i_mul_24")->notes,
              (std::vector<std::string>{
                  "1 of 3 atoms owned by connectivity rather than recorded by synthesis"}));
    EXPECT_TRUE(model.find("i_mul_24.i_inner")->notes.empty());
}

TEST(RtlInstanceModel, VerdictsForUnknownInstancesAreIgnoredNotFatal)
{
    // Two files from different elaborations should not crash the panel.
    const auto dir = std::filesystem::temp_directory_path() / "fp_rtlmodel_mismatch";
    const auto verdicts = writeTempJson(
        dir, "validation.json",
        R"({"instances": {"i_does_not_exist": {"verdict": "complete", "atom_count": 1}}})");

    fp_v2::RtlInstanceModel model;
    model.load(loadTable("fp_rtlmodel_mismatch_table", kOwnerTableJson));
    EXPECT_TRUE(model.mergeVerdicts(verdicts));
    EXPECT_EQ(model.find("i_mul_24")->status, "unknown");
}

// [aurora2#1725 stage P7] design_resources.json -> Partition sizing.
//
// Both tiers are post-synthesis, so the clb/dsp/bram columns are always tallied from the
// partition's own atoms and design_resources.json contributes only the tier-2 measurement.
// These pin that split: that the tally is atom-based, and that a measured tile count is
// never folded into the required column.

namespace {

fp_v2::DesignResources makeResources(int tier, std::map<std::string, fp_v2::DesignResourceEntry> instances)
{
    fp_v2::DesignResources resources;
    resources.tier = tier;
    resources.tierName = (tier >= 2) ? "measured from the placement"
                                     : "counted from the post-synthesis netlist";
    resources.instances = std::move(instances);
    return resources;
}

fp_v2::DesignResourceEntry entry(int clbEst, int dsp, int bram)
{
    fp_v2::DesignResourceEntry e;
    e.clbEst = clbEst;
    e.dsp = dsp;
    e.bram = bram;
    return e;
}

}  // namespace

// One partition holding `elements`, and what DeviceGrid says it needs.
fp_v2::ResourceTally requiredFor(fp_v2::DeviceGrid& device, const std::vector<fp_v2::HierarhyElement>& elements,
                              const std::string& name = "p")
{
    auto partition = std::make_shared<fp_v2::Partition>(device.context(), name);
    for (const fp_v2::HierarhyElement& element : elements) {
        partition->addElement(element);
    }
    device.addPartition(partition);
    return device.requiredResources().at(partition->id());
}

TEST(PartitionResources, AnElementWithNoAtomsContributesNothing)
{
    fp_v2::DeviceGrid device(genTestDescriptor());
    const auto ctx = device.context();
    // The panel does not open before synthesis, so an element with no atoms is a genuinely
    // empty instance rather than a not-yet-synthesised one. It must contribute 0 -- there is
    // no longer a pre-synthesis estimate to stand in, and inventing one would size a region
    // for logic that does not exist.
    ctx->designResources = makeResources(1, {{"i_mul_24", entry(40, 4, 0)}});

    const fp_v2::ResourceTally need = requiredFor(device, {{"i_mul_24", /*isLeaf*/ true}});
    EXPECT_EQ(need.clbTiles, 0);
    EXPECT_EQ(need.dsp, 0);
}

TEST(PartitionResources, AtomsAreTheOnlySourceOfTheRequiredColumns)
{
    fp_v2::DeviceGrid device(genTestDescriptor());
    const auto ctx = device.context();
    // An element that HAS atoms is counted from them, exactly. design_resources.json names
    // this instance with a clb_est of 40 and that figure must not reach the column.
    ctx->designResources = makeResources(1, {{"i_mul_24", entry(40, 4, 0)}});

    const fp_v2::ResourceTally need = requiredFor(
        device, {{"i_mul_24", /*isLeaf*/ true,
                  std::set<std::string>{"i_mul_24.a0", "i_mul_24.a1", "i_mul_24.a2"}}});
    EXPECT_EQ(need.clbTiles, 1);  // 3 atoms / 14 per tile, rounded up
    EXPECT_EQ(need.dsp, 0);
}

TEST(PartitionResources, AnAtomCountsOnceForItsDeepestElement)
{
    // A parent lists its child's atoms too. The child's partition takes them, as the
    // Issues list and the constraint writer count them.
    fp_v2::DeviceGrid device(genTestDescriptor());
    const fp_v2::HierarhyElement parent{"core", true, {"core.a", "core.u.b", "core.u.c"}};
    const fp_v2::HierarhyElement child{"core.u", true, {"core.u.b", "core.u.c"}};
    device.context()->setAtomsPerTile(1);

    EXPECT_EQ(requiredFor(device, {parent, child}).clbTiles, 3) << "not 5";

    fp_v2::DeviceGrid split(genTestDescriptor());
    split.context()->setAtomsPerTile(1);
    EXPECT_EQ(requiredFor(split, {parent}, "p1").clbTiles, 3);
    const fp_v2::ResourceTally inner = requiredFor(split, {child}, "p2");
    EXPECT_EQ(inner.clbTiles, 2);
    const std::map<int, fp_v2::ResourceTally> all = split.requiredResources();
    int total = 0;
    for (const auto& [id, tally] : all) total += tally.clbTiles;
    EXPECT_EQ(total, 3) << "the parent's partition gives up the child's atoms";
}

TEST(PartitionResources, ADspV4CountsOneTilePerMultiplier)
{
    fp_v2::DeviceGrid device(genTestDescriptor());
    const auto ctx = device.context();
    // One DSP-V4 is several QL_DSP4_* leaf atoms in one tile; only its QL_DSP4_MULT
    // counts, in both the partition column and the selection tally.
    const std::set<std::string> atoms{"u.QL_DSP4.u_mult", "u.QL_DSP4.g_acc.ff",
                                      "u.QL_DSP4.g_add.u_alu"};
    const fp_v2::AtomTypeMap types{{"u.QL_DSP4.u_mult", "QL_DSP4_MULT"},
                                {"u.QL_DSP4.g_acc.ff", "QL_DSP4_ACC_DFFRE_64"},
                                {"u.QL_DSP4.g_add.u_alu", "QL_DSP4_ALU_ADD"}};
    ctx->atomTypes = types;

    const fp_v2::ResourceTally need = requiredFor(device, {{"u", /*isLeaf*/ true, atoms}});
    EXPECT_EQ(need.dsp, 1);
    EXPECT_EQ(need.clbTiles, 0);

    const fp_v2::ResourceTally tally = fp_v2::tallyResources(atoms, 14, types);
    EXPECT_EQ(tally.dsp, 1);
    EXPECT_EQ(tally.atoms(), 3);

}

TEST(PartitionResources, DesignResourceEntriesNeverFeedThePerPartitionTally)
{
    fp_v2::DeviceGrid device(genTestDescriptor());
    const auto ctx = device.context();
    // The entries NEST -- an ancestor's counts already include its descendants' -- so adding
    // them to a per-partition tally would double-count a partition holding both a parent and
    // a child. The tally is atom-based for exactly that reason.
    ctx->designResources = makeResources(2, {{"i_mul_24", entry(40, 4, 0)}});

    const fp_v2::ResourceTally need = requiredFor(device, {{"i_mul_24", /*isLeaf*/ true}});
    EXPECT_EQ(need.clbTiles, 0);
    EXPECT_EQ(need.dsp, 0);
}

TEST(PartitionResources, NoDesignResourcesFileLeavesTheOldBehaviourUntouched)
{
    // A project that has never been compiled, or a device whose template has no P2/P3
    // blocks, must behave exactly as it did before this stage existed.
    fp_v2::DeviceGrid device(genTestDescriptor());

    EXPECT_EQ(requiredFor(device, {{"i_mul_24", /*isLeaf*/ true}}).clbTiles, 0);
    EXPECT_FALSE(device.context()->designResources.valid());
}

// [aurora2#1725 stage P7] tier-2 measured tiles, and the ancestor collapse they need.

namespace {

fp_v2::DesignResourceEntry entryWithActual(int clbEst, int clbActual, bool shared = false)
{
    fp_v2::DesignResourceEntry e;
    e.clbEst = clbEst;
    e.clbActual = clbActual;
    e.hasClbActual = true;
    e.clbActualShared = shared;
    return e;
}

}  // namespace

TEST(PartitionResources, NestedMeasuredTilesAreNotCountedTwice)
{
    const auto ctx = std::make_shared<fp_v2::FloorplanContext>();
    // atomsets.json entries NEST, so a parent's clb_actual already includes its children's.
    // A partition holding both must count the parent only.
    ctx->designResources = makeResources(2, {
        {"dut", entryWithActual(100, 90)},
        {"dut.a", entryWithActual(40, 35)},
    });

    fp_v2::Partition partition(ctx, "p");
    partition.addElement(fp_v2::HierarhyElement{"dut", true});
    partition.addElement(fp_v2::HierarhyElement{"dut.a", true});

    EXPECT_EQ(partition.resourceContribution().clbActual, 90);  // not 125

}

TEST(PartitionResources, SiblingsOnDifferentBranchesStillAddUp)
{
    const auto ctx = std::make_shared<fp_v2::FloorplanContext>();
    // Only ancestors collapse -- two unrelated instances are both maximal.
    ctx->designResources = makeResources(2, {
        {"dut.a", entryWithActual(40, 35)},
        {"dut.b", entryWithActual(25, 20)},
    });

    fp_v2::Partition partition(ctx, "p");
    partition.addElement(fp_v2::HierarhyElement{"dut.a", true});
    partition.addElement(fp_v2::HierarhyElement{"dut.b", true});

    EXPECT_EQ(partition.resourceContribution().clbActual, 55);

}

TEST(PartitionResources, APatternSumsTheMeasuredTilesOfTheInstancesItMatches)
{
    const auto ctx = std::make_shared<fp_v2::FloorplanContext>();
    ctx->designResources = makeResources(2, {
        {"cluster[0]", entryWithActual(2, 2)},
        {"cluster[0].clb", entryWithActual(2, 2)},
        {"cluster[1]", entryWithActual(2, 3)},
        {"other", entryWithActual(5, 5)},
    });

    fp_v2::Partition partition(ctx, "p");
    partition.addElement(fp_v2::HierarhyElement{"cluster[*].*", false});

    const auto contribution = partition.resourceContribution();
    EXPECT_TRUE(contribution.hasActual);
    EXPECT_EQ(contribution.clbActual, 5);
    EXPECT_FALSE(contribution.actualPartial);

}

TEST(PartitionResources, APatternThatMatchesNothingIsPartial)
{
    const auto ctx = std::make_shared<fp_v2::FloorplanContext>();
    ctx->designResources = makeResources(2, {{"other", entryWithActual(5, 5)}});

    fp_v2::Partition partition(ctx, "p");
    partition.addElement(fp_v2::HierarhyElement{"cluster[*].*", false});

    const auto contribution = partition.resourceContribution();
    EXPECT_FALSE(contribution.hasActual);
    EXPECT_TRUE(contribution.actualPartial);

}

TEST(PartitionResources, MeasuredTilesAreReportedSeparatelyFromTheEstimate)
{
    const auto ctx = std::make_shared<fp_v2::FloorplanContext>();
    // clb_actual is a measurement and clb_est a projection; they must not be conflated.
    ctx->designResources = makeResources(2, {{"i_a", entryWithActual(40, 37)}});

    fp_v2::Partition partition(ctx, "p");
    partition.addElement(fp_v2::HierarhyElement{"i_a", true});

    const auto contribution = partition.resourceContribution();
    EXPECT_TRUE(contribution.hasActual);
    EXPECT_EQ(contribution.clbActual, 37);
    EXPECT_FALSE(contribution.actualShared);

}

TEST(PartitionResources, SharedClustersMakeTheMeasuredTotalAnUpperBound)
{
    const auto ctx = std::make_shared<fp_v2::FloorplanContext>();
    // A cluster holding atoms from two branches is counted for both, so the sum over-counts
    // and the UI must not present it as exact.
    ctx->designResources = makeResources(2, {
        {"i_a", entryWithActual(10, 8, /*shared*/ true)},
    });

    fp_v2::Partition partition(ctx, "p");
    partition.addElement(fp_v2::HierarhyElement{"i_a", true});

    EXPECT_TRUE(partition.resourceContribution().actualShared);

}

TEST(PartitionResources, AnElementWithNoMeasurementMarksTheTotalIncomplete)
{
    const auto ctx = std::make_shared<fp_v2::FloorplanContext>();
    // Silently summing what IS measured would understate the partition without saying so.
    ctx->designResources = makeResources(2, {{"i_a", entryWithActual(10, 8)}});

    fp_v2::Partition partition(ctx, "p");
    partition.addElement(fp_v2::HierarhyElement{"i_a", true});
    partition.addElement(fp_v2::HierarhyElement{"i_unknown", true});

    const auto contribution = partition.resourceContribution();
    EXPECT_TRUE(contribution.hasActual);
    EXPECT_TRUE(contribution.actualPartial);

}

TEST(PartitionResources, NoPlacementMeansNoMeasuredTiles)
{
    const auto ctx = std::make_shared<fp_v2::FloorplanContext>();
    // Tiers 1 and 2 have no clb_actual at all; the column must stay empty rather than 0.
    ctx->designResources = makeResources(2, {{"i_a", entry(10, 0, 0)}});

    fp_v2::Partition partition(ctx, "p");
    partition.addElement(fp_v2::HierarhyElement{"i_a", true});

    EXPECT_FALSE(partition.resourceContribution().hasActual);

}

// [aurora2#1725] DeviceGrid::checkIssues() severity. Shared by the panel, which refuses to
// save a .qdc that has errors, and by the batch checker, which fails the compile on them --
// so which bucket a check lands in decides whether the user is stopped or merely told.

namespace {

// One partition holding `atoms`, constrained to the region spanned by the two tile indexes.
fp_v2::PartitionPtr constrain(fp_v2::DeviceGrid& device,
                           const fp_v2::Tile::Index& bottomLeftIndex,
                           const fp_v2::Tile::Index& topRightIndex,
                           const std::set<std::string>& atoms)
{
    fp_v2::RegionPtr region = std::make_shared<fp_v2::Region>(device.context()->nextRegionId++, 
        findBottomLeftTilePoint(device, bottomLeftIndex).value(),
        findTopRightTilePoint(device, topRightIndex).value());
    region->setTiles(device.findTiles(region->rect()));

    fp_v2::PartitionPtr partition = std::make_shared<fp_v2::Partition>(device.context(), "p");
    partition->addElement(fp_v2::HierarhyElement{"dut.i_a", /*isLeaf*/ true, atoms});
    partition->addRegion(region);
    device.addPartition(partition);
    return partition;
}

std::set<std::string> atoms(const std::string& prefix, int count)
{
    std::set<std::string> names;
    for (int i = 0; i < count; ++i) {
        names.insert(prefix + std::to_string(i));
    }
    return names;
}

bool mentions(const std::unordered_map<std::string, std::string>& issues,
              const std::string& fragment)
{
    for (const auto& [what, tip]: issues) {
        if (what.find(fragment) != std::string::npos) {
            return true;
        }
    }
    return false;
}

}  // namespace

TEST(FloorplanIssues, AClbShortfallIsAWarningNamingThePartition)
{
    // The clb figure is an estimate (atoms over an atoms-per-tile hint), so by decision D4 a
    // shortfall is a warning that names the partition; VPR's packer is the hard check.

    fp_v2::DeviceGrid device(genTestDescriptor());
    // clb(2,2):clb(2,4) is 3 clb tiles; 100 atoms at 14 per tile needs 8.
    fp_v2::PartitionPtr partition = constrain(device, {2, 2}, {2, 4}, atoms("dut.i_a.lut", 100));
    ASSERT_EQ(partition->clbAvailableCount(), 3);
    ASSERT_EQ(device.requiredResources().at(partition->id()).clbTiles, 8);

    const fp_v2::DeviceGrid::IssuesPtr issues = device.checkIssues();
    EXPECT_TRUE(mentions(issues->warnings, "needs 8 clb tiles but only 3 available"));
    EXPECT_FALSE(mentions(issues->errors, "clb tiles but only"));
}

TEST(FloorplanIssues, ADspShortfallIsAnErrorToo)
{
    // dsp/bram carry none of the clb estimate's uncertainty -- one atom is one whole tile --
    // so a shortfall there is arithmetic, not a guess.

    fp_v2::DeviceGrid device(genTestDescriptor());
    fp_v2::PartitionPtr partition =
        constrain(device, {7, 2}, {7, 5}, atoms("dut.i_a.QL_DSPV2_MULT_", 9));
    const int available = partition->dspAvailableCount();
    ASSERT_GT(available, 0);
    ASSERT_GT(device.requiredResources().at(partition->id()).dsp, available);

    const fp_v2::DeviceGrid::IssuesPtr issues = device.checkIssues();
    EXPECT_TRUE(mentions(issues->errors,
                         "needs 9 dsp tiles but only " + std::to_string(available) +
                             " available"));
    EXPECT_FALSE(mentions(issues->warnings, "dsp tiles but only"));
}

TEST(FloorplanIssues, EnoughClbTilesButNoPackingSlackIsAWarningToo)
{
    // A region that MEETS the clb estimate with nothing to spare is where packing actually
    // breaks, because the estimate runs optimistic: on fft256, dut.instPerm20009 estimated
    // 20 clb and filled all 22 tiles it was given. A warning, like the shortfall (D4).

    fp_v2::DeviceGrid device(genTestDescriptor());
    // 3 clb tiles for 29 atoms -> 3 required, exactly met, nothing spare.
    fp_v2::PartitionPtr partition = constrain(device, {2, 2}, {2, 4}, atoms("dut.i_a.lut", 29));
    ASSERT_EQ(partition->clbAvailableCount(), 3);
    ASSERT_EQ(device.requiredResources().at(partition->id()).clbTiles, 3);

    const fp_v2::DeviceGrid::IssuesPtr issues = device.checkIssues();
    EXPECT_TRUE(mentions(issues->warnings, "little packing slack"));
    EXPECT_TRUE(issues->errors.empty());
}

TEST(FloorplanIssues, ARegionWithRoomToSpareIsNoIssueAtAll)
{
    // The other side of the margin: clear it and nothing is reported. Without this, the two
    // checks above would still pass if every floorplan were declared an error.

    fp_v2::DeviceGrid device(genTestDescriptor());
    // clb(2,2):clb(2,9) is 8 clb tiles; 29 atoms need 3, so there is well over the 25%
    // headroom the margin asks for.
    fp_v2::PartitionPtr partition = constrain(device, {2, 2}, {2, 9}, atoms("dut.i_a.lut", 29));
    ASSERT_EQ(device.requiredResources().at(partition->id()).clbTiles, 3);
    ASSERT_GE(partition->clbAvailableCount(), 4);

    const fp_v2::DeviceGrid::IssuesPtr issues = device.checkIssues();
    EXPECT_TRUE(issues->errors.empty());
    EXPECT_FALSE(mentions(issues->warnings, "little packing slack"));
}

TEST(FloorplanIssues, ARegionPartlyOutsideTheDeviceIsAWarning)
{
    // Its tiles beyond the edge do not exist, so the region is smaller than the .qdc says.

    const std::string outside = "'p' has a region partly outside the device";
    const auto check = [](const fp_v2::Tile::Index& bottomLeft, const fp_v2::Tile::Index& topRight) {
        fp_v2::DeviceGrid device(genTestDescriptor());
        const auto partition = std::make_shared<fp_v2::Partition>(device.context(), "p");
        device.addPartition(partition);
        device.restoreRegion(partition, bottomLeft, topRight);
        return *device.checkIssues();
    };
    const int right = genTestDescriptor()->columns();
    const int top = genTestDescriptor()->rows();

    EXPECT_FALSE(mentions(check({1, 1}, {right, top}).warnings, outside));
    EXPECT_TRUE(mentions(check({2, 2}, {right + 1, 4}).warnings, outside));
    EXPECT_TRUE(mentions(check({2, 2}, {4, top + 1}).warnings, outside));
    EXPECT_TRUE(mentions(check({0, 2}, {4, 4}).warnings, outside));
    EXPECT_TRUE(mentions(check({2, 0}, {4, 4}).warnings, outside));

    // Wholly outside, it has no tile: the error says so, and the warning would only repeat it.
    const auto off = check({right + 5, top + 5}, {right + 9, top + 9});
    EXPECT_TRUE(mentions(off.errors, "'p' has region with no any tiles"));
    EXPECT_FALSE(mentions(off.warnings, outside));
}

TEST(FloorplanIssues, AGridWithNoDeviceHasNoIssues)
{
    fp_v2::DeviceGrid device;
    EXPECT_TRUE(device.checkIssues()->errors.empty());
    EXPECT_TRUE(device.checkIssues()->warnings.empty());
}

namespace {

// One partition naming `paths`, constrained to clb(2,2):clb(2,9).
fp_v2::PartitionPtr constrainNames(fp_v2::DeviceGrid& device, const std::vector<std::string>& paths,
                                const std::string& name = "p")
{
    fp_v2::RegionPtr region = std::make_shared<fp_v2::Region>(device.context()->nextRegionId++, 
        findBottomLeftTilePoint(device, {2, 2}).value(),
        findTopRightTilePoint(device, {2, 9}).value());
    region->setTiles(device.findTiles(region->rect()));

    fp_v2::PartitionPtr partition = std::make_shared<fp_v2::Partition>(device.context(), name);
    for (const std::string& path: paths) {
        partition->addElement(fp_v2::HierarhyElement{path, /*isLeaf*/ true});
    }
    partition->addRegion(region);
    device.addPartition(partition);
    return partition;
}

}  // namespace

TEST(FloorplanIssues, ANameOutsideTheTableIsAWarning)
{
    // It may be a net or an input pad, which only the constraint writer can resolve; the
    // writer stops on a name that is neither.

    fp_v2::DeviceGrid device(genTestDescriptor());
    device.setRtlInstances({"top", "dut", "dut.i_a"});
    constrainNames(device, {"dut.i_typo"});

    const fp_v2::DeviceGrid::IssuesPtr issues = device.checkIssues();
    EXPECT_TRUE(mentions(issues->warnings, "names 'dut.i_typo', which is neither"));
    EXPECT_FALSE(mentions(issues->errors, "dut.i_typo"));
}

TEST(FloorplanIssues, AnAtomOfTheTableIsAKnownName)
{
    // A hard block instantiated in the top module is an atom, not an RTL instance.

    fp_v2::DeviceGrid device(genTestDescriptor());
    device.setRtlInstances({"top"});
    device.context()->atomTypes = {{"spram_x36_inst", "TDP_ECC36K_BRAM_A_X9_B_X36_nonsplit"}};
    constrainNames(device, {"spram_x36_inst"});

    const fp_v2::DeviceGrid::IssuesPtr issues = device.checkIssues();
    EXPECT_FALSE(mentions(issues->errors, "spram_x36_inst"));
    EXPECT_FALSE(mentions(issues->warnings, "spram_x36_inst"));
}

TEST(FloorplanIssues, AConstantDriverIsAWarningNotAnError)
{
    // $false/$true/$undef are atoms synthesis adds to drive constants. VPR places them, but
    // the panel has no row for them and shows their partition empty.

    fp_v2::DeviceGrid device(genTestDescriptor());
    device.setRtlInstances({"top", "dut", "dut.i_a"});
    device.context()->atomTypes = {{"$false", "$const"}};
    constrainNames(device, {"$false"});

    const fp_v2::DeviceGrid::IssuesPtr issues = device.checkIssues();
    EXPECT_TRUE(mentions(issues->warnings, "names '$false', a constant driver"));
    EXPECT_FALSE(mentions(issues->errors, "$false"));
}

TEST(FloorplanIssues, InstancesTheirParentsAndGlobsAreKnownNames)
{
    // "cluster[0]" is a generate label: never an instance itself, only the parent of one.

    fp_v2::DeviceGrid device(genTestDescriptor());
    device.setRtlInstances({"top", "dut", "dut.i_a", "cluster[0].clb"});
    constrainNames(device, {"top", "dut.i_a", "cluster[0]", "clust*[0]"});

    const fp_v2::DeviceGrid::IssuesPtr issues = device.checkIssues();
    EXPECT_FALSE(mentions(issues->errors, "RTL hierarchy"));
    EXPECT_FALSE(mentions(issues->warnings, "RTL hierarchy"));
}

TEST(FloorplanIssues, APadInAPartitionIsAnError)
{
    // A region holds only clb, bram and dsp tiles; a pad needs an IO tile.

    fp_v2::DeviceGrid device(genTestDescriptor());
    device.setRtlInstances({"top", "core"});
    device.setPorts({"enable", "din[0]", "din[1]"}, {"dout"});
    constrainNames(device, {"enable", "out:dout", "din*"});

    const fp_v2::DeviceGrid::IssuesPtr issues = device.checkIssues();
    EXPECT_TRUE(mentions(issues->errors, "names pads: 'din*', 'enable', 'out:dout'"));
    EXPECT_FALSE(mentions(issues->warnings, "which is neither"));
}

TEST(FloorplanIssues, ABareOutputNameOrAnInstanceGlobIsNotAPad)
{
    // A bare output name stands for the block driving it; c* matches the instance core
    // first, as the constraint writer reads it.

    fp_v2::DeviceGrid device(genTestDescriptor());
    device.setRtlInstances({"top", "core"});
    device.setPorts({"clk"}, {"dout"});
    constrainNames(device, {"dout", "c*"});

    EXPECT_FALSE(mentions(device.checkIssues()->errors, "names pads"));
}

TEST(FloorplanIssues, AGlobThatMatchesOnlyTheTopsNameIsAPortGlob)
{
    // counter_16bit has ports count[*]: count* is about them, not about the top.

    fp_v2::DeviceGrid device(genTestDescriptor());
    device.context()->top = "counter_16bit";
    device.setRtlInstances({"counter_16bit"});
    device.setPorts({"enable"}, {"count[0]", "count[1]"});
    constrainNames(device, {"count*"});

    EXPECT_TRUE(mentions(device.checkIssues()->errors, "names pads: 'count*'"));
}

TEST(FloorplanIssues, AnOutPadIsAnErrorWithoutAPortList)
{
    fp_v2::DeviceGrid device(genTestDescriptor());
    constrainNames(device, {"out:dout"});

    EXPECT_TRUE(mentions(device.checkIssues()->errors, "names pads: 'out:dout'"));
}

TEST(FloorplanIssues, AnInstanceInTwoPartitionsIsAnError)
{
    fp_v2::DeviceGrid device(genTestDescriptor());
    device.setRtlInstances({"top", "core", "core.u_a"});
    constrainNames(device, {"core"}, "p1");
    constrainNames(device, {"core"}, "p2");

    EXPECT_TRUE(mentions(device.checkIssues()->errors, "'core' is in partitions 'p1' and 'p2'"));
}

TEST(FloorplanIssues, AnInstanceInsideAnotherPartitionsInstanceIsNotAnError)
{
    // Each atom goes to its deepest constrained instance, so the writer takes this.
    fp_v2::DeviceGrid device(genTestDescriptor());
    device.setRtlInstances({"top", "core", "core.u_a"});
    constrainNames(device, {"core"}, "p1");
    constrainNames(device, {"core.u_a"}, "p2");

    EXPECT_FALSE(mentions(device.checkIssues()->errors, "is in partitions"));
}

TEST(FloorplanIssues, AGlobYieldsToAnExactNameButNotToAnotherGlob)
{
    {
        fp_v2::DeviceGrid device(genTestDescriptor());
        device.setRtlInstances({"top", "u_a", "u_b"});
        constrainNames(device, {"u_*"}, "p1");
        constrainNames(device, {"u_a"}, "p2");
        EXPECT_FALSE(mentions(device.checkIssues()->errors, "is in partitions"));
    }
    {
        fp_v2::DeviceGrid device(genTestDescriptor());
        device.setRtlInstances({"top", "u_a", "u_b"});
        constrainNames(device, {"u_*"}, "p1");
        constrainNames(device, {"*_a"}, "p2");
        EXPECT_TRUE(mentions(device.checkIssues()->errors, "'*_a' is in partitions 'p1' and 'p2'"));
    }
}

TEST(FloorplanIssues, AnAtomNamedInTwoPartitionsIsAnError)
{
    fp_v2::DeviceGrid device(genTestDescriptor());
    device.setRtlInstances({"top", "core"});
    device.context()->atomTypes = {{"q_reg", "sdffre"}};
    constrainNames(device, {"q_reg"}, "p1");
    constrainNames(device, {"q_reg"}, "p2");

    EXPECT_TRUE(mentions(device.checkIssues()->errors, "atom 'q_reg' is in partitions 'p1' and 'p2'"));
}

TEST(FloorplanIssues, AMergedAtomOwnedFromTwoPartitionsIsAnError)
{
    // The second owner falls back to the top, which p1 holds.
    fp_v2::DeviceGrid device(genTestDescriptor());
    device.setRtlInstances({"top", "u_a", "u_b"});
    device.context()->top = "top";
    device.context()->mergedAtomOwners = {{"bram0", {"u_a", "u_b"}}};
    constrainNames(device, {"top"}, "p1");
    constrainNames(device, {"u_a"}, "p2");

    EXPECT_TRUE(mentions(device.checkIssues()->errors,
                         "Atom 'bram0' holds logic of instances placed in partitions 'p1', 'p2'"));
}

TEST(FloorplanIssues, AMergedAtomOwnedFromOnePartitionIsNotAnError)
{
    fp_v2::DeviceGrid device(genTestDescriptor());
    device.setRtlInstances({"top", "u_a", "u_b"});
    device.context()->mergedAtomOwners = {{"bram0", {"u_a", "u_b"}}};
    constrainNames(device, {"u_a", "u_b"}, "p1");

    EXPECT_FALSE(mentions(device.checkIssues()->errors, "holds logic of instances"));
}

TEST(FloorplanIssues, WithoutAnInstanceListNoNameIsChecked)
{
    fp_v2::DeviceGrid device(genTestDescriptor());
    constrainNames(device, {"dut.i_typo"});

    const fp_v2::DeviceGrid::IssuesPtr issues = device.checkIssues();
    EXPECT_FALSE(mentions(issues->errors, "RTL hierarchy"));
}

// [aurora2#1725] QdcSerializer round-trip safety. This file persists the user's floorplan,
// so a defect here loses work rather than merely reporting the wrong number.

namespace {

std::filesystem::path writeQdc(const std::string& dirName, const std::string& content)
{
    const auto dir = std::filesystem::temp_directory_path() / dirName;
    std::filesystem::create_directories(dir);
    const auto path = dir / "fp.qdc";
    std::ofstream out(path);
    out << content;
    out.close();
    return path;
}

std::string readAll(const std::filesystem::path& path)
{
    std::ifstream in(path);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

}  // namespace

TEST(QdcSerializer, CommentsSurviveASaveRoundTrip)
{
    // readCommands() stripped a comment to an empty string and skipped it, so it never
    // reached load(); m_reservedContent is filled only from the lines load() receives, so
    // every comment was destroyed by the next save. The testcase .qdc files carry their
    // entire rationale in exactly such headers.
    const auto qdc = writeQdc("fp_qdc_comments",
                              "# why this floorplan exists\n"
                              "# second line of the rationale\n"
                              "\n"
                              "set_region i_a clb(2,4) p1\n");

    fp_v2::DeviceGrid device(genTestDescriptor());
    fp_v2::QdcSerializer serializer;
    serializer.load(device, qdc);
    ASSERT_TRUE(serializer.save(device, qdc));

    const std::string content = readAll(qdc);
    EXPECT_NE(content.find("# why this floorplan exists"), std::string::npos);
    EXPECT_NE(content.find("# second line of the rationale"), std::string::npos);
    // ...and the command itself is still there.
    EXPECT_NE(content.find("set_region"), std::string::npos);
}

TEST(QdcSerializer, MalformedCoordinatesAreASyntaxErrorNotACrash)
{
    // The .qdc is user-editable, so std::stoi's input is untrusted. Nothing in the load path
    // catches, and load() runs from a Qt slot, so a typo took the whole IDE down.
    const auto qdc = writeQdc("fp_qdc_badcoord", "set_region i_a clb(abc,2) p1\n");

    fp_v2::DeviceGrid device(genTestDescriptor());
    fp_v2::QdcSerializer serializer;
    EXPECT_NO_THROW(serializer.load(device, qdc));
}

TEST(QdcSerializer, OutOfRangeCoordinatesAreASyntaxErrorNotACrash)
{
    // stoi throws out_of_range as readily as invalid_argument.
    const auto qdc = writeQdc("fp_qdc_bigcoord",
                              "set_region i_a clb(999999999999999999999,2) p1\n");

    fp_v2::DeviceGrid device(genTestDescriptor());
    fp_v2::QdcSerializer serializer;
    EXPECT_NO_THROW(serializer.load(device, qdc));
}

TEST(QdcSerializer, ATrailingCommentDoesNotBreakTheCommandOnTheSameLine)
{
    const auto qdc = writeQdc("fp_qdc_trailing", "set_region i_a clb(2,4) p1  # note\n");

    fp_v2::DeviceGrid device(genTestDescriptor());
    fp_v2::QdcSerializer serializer;
    serializer.load(device, qdc);
    ASSERT_EQ(device.partitions().size(), 1u);
    EXPECT_EQ(device.partitions().at(0)->name(), "p1");
}

TEST(QdcSerializer, ATrailingCommentSurvivesOnItsOwnLine)
{
    // It annotates THIS constraint, so hoisting it to the top of the file with the
    // standalone comments would strip it of its referent. It rides on the partition.
    const auto qdc = writeQdc("fp_qdc_trailing_rt",
                              "set_region i_a clb(2,4) p1  # keep near the DSP column\n");

    fp_v2::DeviceGrid device(genTestDescriptor());
    fp_v2::QdcSerializer serializer;
    serializer.load(device, qdc);
    ASSERT_TRUE(serializer.save(device, qdc));

    const std::string content = readAll(qdc);
    const auto commandPos = content.find("set_region");
    const auto commentPos = content.find("# keep near the DSP column");
    ASSERT_NE(commandPos, std::string::npos);
    ASSERT_NE(commentPos, std::string::npos);
    EXPECT_GT(commentPos, commandPos) << "must stay after its command, not hoisted above it";
    // ...and on the SAME line: the serializer writes the command with "\\\n" continuations,
    // so what must not appear between them is a bare newline ending the command.
    const std::string between = content.substr(commandPos, commentPos - commandPos);
    EXPECT_EQ(between.find("\n\n"), std::string::npos)
        << "the comment must not be separated from its command by a blank line";
}

TEST(QdcSerializer, APartitionWithoutACommentGetsNoStrayHash)
{
    const auto qdc = writeQdc("fp_qdc_nocomment", "set_region i_a clb(2,4) p1\n");

    fp_v2::DeviceGrid device(genTestDescriptor());
    fp_v2::QdcSerializer serializer;
    serializer.load(device, qdc);
    ASSERT_TRUE(serializer.save(device, qdc));

    const std::string content = readAll(qdc);
    const std::string header = std::string(fp_v2::QdcSerializer::kVersionHeader) + "\n";
    ASSERT_EQ(content.compare(0, header.size(), header), 0);
    EXPECT_EQ(content.find('#', header.size()), std::string::npos);
}

TEST(QdcSerializer, SaveWritesTheVersionHeaderOnce)
{
    const std::string header = std::string(fp_v2::QdcSerializer::kVersionHeader) + "\n";
    const auto qdc = writeQdc("fp_qdc_version", header + "# rationale\nset_region i_a clb(2,4) p1\n");

    fp_v2::DeviceGrid device(genTestDescriptor());
    fp_v2::QdcSerializer serializer;
    serializer.load(device, qdc);
    ASSERT_TRUE(serializer.save(device, qdc));
    serializer.load(device, qdc);
    ASSERT_TRUE(serializer.save(device, qdc));

    const std::string content = readAll(qdc);
    EXPECT_EQ(content.compare(0, header.size() + 12, header + "# rationale\n"), 0);
    EXPECT_EQ(content.find(header, 1), std::string::npos);
}

TEST(QdcSerializer, TheFirstNonBlankLineDecidesTheVersion)
{
    EXPECT_TRUE(fp_v2::QdcSerializer::isVersion2(writeQdc("fp_ver_lf", "# version 2.0\nset_region i_a clb(2,4)\n")));
    EXPECT_TRUE(fp_v2::QdcSerializer::isVersion2(writeQdc("fp_ver_crlf", "# version 2.0\r\n")));
    EXPECT_TRUE(fp_v2::QdcSerializer::isVersion2(writeQdc("fp_ver_bom", "\xEF\xBB\xBF# version 2.0\n")));
    EXPECT_FALSE(fp_v2::QdcSerializer::isVersion2(writeQdc("fp_ver_legacy", "set_region out[0] dsp(18,2)\n")));
    EXPECT_FALSE(fp_v2::QdcSerializer::isVersion2(writeQdc("fp_ver_second", "# rationale\n# version 2.0\n")));
    EXPECT_FALSE(fp_v2::QdcSerializer::isVersion2(writeQdc("fp_ver_extra", "# version 2.0 draft\n")));
    EXPECT_TRUE(fp_v2::QdcSerializer::isVersion2(writeQdc("fp_ver_nospace", "#version 2.0\n")));
    EXPECT_TRUE(fp_v2::QdcSerializer::isVersion2(writeQdc("fp_ver_case", "# Version 2\n")));
    EXPECT_TRUE(fp_v2::QdcSerializer::isVersion2(writeQdc("fp_ver_spaces", "  #  version   2.0  \n")));
    EXPECT_TRUE(fp_v2::QdcSerializer::isVersion2(writeQdc("fp_ver_blank_first", "\n\n# version 2.0\n")));
    EXPECT_FALSE(fp_v2::QdcSerializer::isVersion2(writeQdc("fp_ver_21", "# version 2.1\n")));
    EXPECT_FALSE(fp_v2::QdcSerializer::isVersion2(writeQdc("fp_ver_3", "# version 3\n")));
    EXPECT_FALSE(fp_v2::QdcSerializer::isVersion2(writeQdc("fp_ver_empty", "")));
    EXPECT_FALSE(fp_v2::QdcSerializer::isVersion2(std::filesystem::temp_directory_path() / "fp_ver_missing_no_such.qdc"));
}

TEST(QdcSerializer, ALegacyFileNamesItsNearMissVersionLine)
{
    using fp_v2::QdcSerializer;
    EXPECT_EQ(QdcSerializer::versionLineOfALegacyFile(writeQdc("fp_near_nospace", "#version 2.0\n")),
              std::nullopt);
    EXPECT_EQ(QdcSerializer::versionLineOfALegacyFile(writeQdc("fp_near_21", "# Version 2.1\n")),
              "line 1: # Version 2.1");
    EXPECT_EQ(QdcSerializer::versionLineOfALegacyFile(
                  writeQdc("fp_near_below", "# rationale\n# version 2.0\nset_region i_a clb(2,4)\n")),
              "line 2: # version 2.0");
    EXPECT_EQ(QdcSerializer::versionLineOfALegacyFile(writeQdc("fp_near_v2", "# version 2.0\n# version 2.0\n")),
              std::nullopt);
    EXPECT_EQ(QdcSerializer::versionLineOfALegacyFile(writeQdc("fp_near_legacy", "# versioning notes\nset_region out[0] dsp(18,2)\n")),
              std::nullopt);
    EXPECT_EQ(QdcSerializer::versionLineOfALegacyFile(std::filesystem::temp_directory_path() / "fp_near_missing.qdc"),
              std::nullopt);
}

TEST(QdcSerializer, ASetRegionCommandIsItsFirstWord)
{
    using fp_v2::QdcSerializer;
    EXPECT_TRUE(QdcSerializer::isSetRegionCommand("set_region i_a clb(2,4) p1"));
    EXPECT_TRUE(QdcSerializer::isSetRegionCommand("set_region\ti_a clb(2,4) p1"));
    EXPECT_TRUE(QdcSerializer::isSetRegionCommand("  \tset_region i_a clb(2,4)"));
    EXPECT_FALSE(QdcSerializer::isSetRegionCommand("set_regions i_a clb(2,4)"));
    EXPECT_FALSE(QdcSerializer::isSetRegionCommand("# set_region i_a clb(2,4)"));
    EXPECT_FALSE(QdcSerializer::isSetRegionCommand("set_io_side top a"));
    EXPECT_FALSE(QdcSerializer::isSetRegionCommand(""));
}

TEST(QdcSerializer, SaveRewritesAnyVersionSpellingAsTheHeader)
{
    const auto qdc = writeQdc("fp_save_spelling", "#Version 2\nset_region i_a clb(2,4) p1\n");
    fp_v2::DeviceGrid device(genTestDescriptor());
    fp_v2::QdcSerializer serializer;
    serializer.load(device, qdc);
    ASSERT_TRUE(serializer.save(device, qdc));

    const std::string content = readAll(qdc);
    const std::string header{fp_v2::QdcSerializer::kVersionHeader};
    EXPECT_EQ(content.compare(0, header.size() + 1, header + "\n"), 0);
    EXPECT_EQ(content.find("#Version"), std::string::npos);
    EXPECT_EQ(content.find(header, 1), std::string::npos);
}

TEST(QdcSerializer, ATrailingCommentDoesNotStealThePartitionName)
{
    // The name is taken only when there are exactly four tokens, so a comment left in the
    // line would push the count past four and the partition would load unnamed.
    const auto qdc = writeQdc("fp_qdc_name_vs_comment",
                              "set_region i_a clb(2,4) p1  # two more words here\n");

    fp_v2::DeviceGrid device(genTestDescriptor());
    fp_v2::QdcSerializer serializer;
    serializer.load(device, qdc);
    ASSERT_EQ(device.partitions().size(), 1u);
    EXPECT_EQ(device.partitions().at(0)->name(), "p1");
}

TEST(QdcSerializer, AnUnparsableRegionIsPreservedRatherThanDiscardedOnSave)
{
    // See QdcSerializer.cpp's own comment on parsing every region before the partition is
    // created: this is the case that regression -- an unparsable coordinate must not destroy
    // the constraint it appears in.
    const auto qdc = writeQdc("fp_qdc_badregion", "set_region i_a clb(abc,2) p1\n");

    fp_v2::DeviceGrid device(genTestDescriptor());
    fp_v2::QdcSerializer serializer;
    serializer.load(device, qdc);

    // Not half-loaded: no partition rather than one that would round-trip without a region.
    EXPECT_TRUE(device.partitions().empty());

    ASSERT_TRUE(serializer.save(device, qdc));
    const std::string content = readAll(qdc);
    EXPECT_NE(content.find("i_a"), std::string::npos);
    EXPECT_NE(content.find("clb(abc,2)"), std::string::npos);
    EXPECT_NE(content.find("p1"), std::string::npos);
}

TEST(QdcSerializer, OneBadRegionDoesNotCostThePartitionItsGoodOnes)
{
    // A partition may hold several regions. Restoring the ones that parsed and dropping the
    // rest would write back a SMALLER partition than the user drew, which is the same silent
    // loss in a less obvious form.
    const auto qdc = writeQdc("fp_qdc_mixedregion",
                              "set_region i_a clb(2,4):clb(4,4),clb(oops,9) p1\n");

    fp_v2::DeviceGrid device(genTestDescriptor());
    fp_v2::QdcSerializer serializer;
    serializer.load(device, qdc);
    EXPECT_TRUE(device.partitions().empty());

    ASSERT_TRUE(serializer.save(device, qdc));
    const std::string content = readAll(qdc);
    EXPECT_NE(content.find("clb(2,4):clb(4,4)"), std::string::npos) << "the good region must survive";
    EXPECT_NE(content.find("clb(oops,9)"), std::string::npos) << "so must the one to be fixed";
}

TEST(QdcSerializer, AValidRegionStillLoadsNormally)
{
    // Guard against the fix over-reaching: well-formed input must be unaffected.
    const auto qdc = writeQdc("fp_qdc_goodregion", "set_region i_a clb(2,4):clb(4,4) p1\n");

    fp_v2::DeviceGrid device(genTestDescriptor());
    fp_v2::QdcSerializer serializer;
    serializer.load(device, qdc);

    ASSERT_EQ(device.partitions().size(), 1u);
    const auto& partition = device.partitions().at(0);
    EXPECT_EQ(partition->name(), "p1");
    EXPECT_EQ(partition->elements().size(), 1u);
    EXPECT_FALSE(partition->regions().empty());
}

namespace {

std::set<std::string> elementPaths(const fp_v2::PartitionPtr& partition)
{
    std::set<std::string> paths;
    for (const fp_v2::HierarhyElement& element : partition->elements()) {
        paths.insert(element.path);
    }
    return paths;
}

}  // namespace

TEST(QdcSerializer, BlanksAfterCommasDoNotSplitTheLists)
{
    const auto qdc = writeQdc("fp_qdc_blanks",
                              "set_region i_a, i_b  clb(2, 2):clb(4,4), clb(6,6) p1\n");

    fp_v2::DeviceGrid device(genTestDescriptor());
    fp_v2::QdcSerializer serializer;
    serializer.load(device, qdc);

    ASSERT_EQ(device.partitions().size(), 1u);
    const auto& partition = device.partitions().at(0);
    EXPECT_EQ(partition->name(), "p1");
    EXPECT_EQ(elementPaths(partition), (std::set<std::string>{"i_a", "i_b"}));
    EXPECT_EQ(partition->regions().size(), 2u);
}

TEST(QdcSerializer, AQuotedNameKeepsItsBlankAndHashThroughARoundTrip)
{
    const auto qdc = writeQdc("fp_qdc_quoted",
                              "set_region \"dut.my inst#1\",i_b clb(2,2):clb(4,4) p1  # note\n");

    fp_v2::DeviceGrid device(genTestDescriptor());
    fp_v2::QdcSerializer serializer;
    serializer.load(device, qdc);
    ASSERT_EQ(device.partitions().size(), 1u);
    EXPECT_EQ(elementPaths(device.partitions().at(0)),
              (std::set<std::string>{"dut.my inst#1", "i_b"}));
    EXPECT_EQ(device.partitions().at(0)->comment(), "# note");

    ASSERT_TRUE(serializer.save(device, qdc));
    fp_v2::DeviceGrid reloaded(genTestDescriptor());
    serializer.load(reloaded, qdc);
    ASSERT_EQ(reloaded.partitions().size(), 1u);
    EXPECT_EQ(elementPaths(reloaded.partitions().at(0)),
              (std::set<std::string>{"dut.my inst#1", "i_b"}));
    EXPECT_EQ(reloaded.partitions().at(0)->name(), "p1");
}

TEST(QdcSerializer, LinesNamingOnePartitionAreMergedIntoIt)
{
    const auto qdc = writeQdc("fp_qdc_merge",
                              "set_region i_a clb(2,2):clb(4,4) p1\n"
                              "set_region i_b clb(6,6) p1\n"
                              "set_region i_c clb(8,8) p2\n");

    fp_v2::DeviceGrid device(genTestDescriptor());
    fp_v2::QdcSerializer serializer;
    serializer.load(device, qdc);

    ASSERT_EQ(device.partitions().size(), 2u);
    const auto& p1 = device.partitions().at(0);
    EXPECT_EQ(p1->name(), "p1");
    EXPECT_EQ(elementPaths(p1), (std::set<std::string>{"i_a", "i_b"}));
    EXPECT_EQ(p1->regions().size(), 2u);

    ASSERT_TRUE(serializer.save(device, qdc));
    const std::string content = readAll(qdc);
    EXPECT_EQ(content.find("p1"), content.rfind("p1")) << "p1 must be written once";
}

TEST(QdcSerializer, CrlfLineEndingsLoadLikeLf)
{
    const auto qdc = writeQdc("fp_qdc_crlf",
                              "# header\r\n"
                              "set_region \\\r\n"
                              "i_a,\\\r\n"
                              "i_b \\\r\n"
                              "clb(2,2):clb(4,4) \\\r\n"
                              "p1\r\n");

    fp_v2::DeviceGrid device(genTestDescriptor());
    fp_v2::QdcSerializer serializer;
    serializer.load(device, qdc);

    ASSERT_EQ(device.partitions().size(), 1u);
    EXPECT_EQ(device.partitions().at(0)->name(), "p1");
    EXPECT_EQ(elementPaths(device.partitions().at(0)), (std::set<std::string>{"i_a", "i_b"}));
}

TEST(QdcSerializer, AnExtraWordIsKeptAsAnUnparsableLine)
{
    fp_v2::DeviceGrid device(genTestDescriptor());
    fp_v2::QdcSerializer serializer;
    serializer.load(device, std::vector<std::string>{"set_region i_a clb(2,2) p1 stray"});
    EXPECT_TRUE(device.partitions().empty());
    EXPECT_FALSE(fp_v2::QdcSerializer::parseSetRegion("set_region i_a clb(2,2) p1 stray"));
    EXPECT_FALSE(fp_v2::QdcSerializer::parseSetRegion("set_region \"i_a clb(2,2) p1"));
}

// [aurora2#1725] "Selected RTL Resources" -- the table under the RTL hierarchy tree that
// says what the selected instances would cost. Selection drives it, deliberately: checking an
// instance assigns it to a partition, so asking "how big would this have to be?" must not be
// a change to the floorplan.

namespace {

// The cell-type counts that go with layoutTestAtoms(), nested the same way: dut.b's entry
// covers dut.b.sub's dsps, exactly as atomsets.json writes it.
fp_v2::AtomResourceMap layoutTestResources()
{
    fp_v2::AtomResourceMap resources;
    resources["dut.a"] = {{"$lut", 28}};
    resources["dut.b"] = {{"$lut", 14}, {"QL_DSPV2_MULT", 3}};
    resources["dut.b.sub"] = {{"QL_DSPV2_MULT", 3}};
    resources["dut.c"] = {{"TDP_ECC36K_BRAM_A1_X18_B1_X18_A2_X18_B2_X18_split", 2}};
    return resources;
}

// Subtree-inclusive atom sets, as atomsets.json writes them: an instance's entry also names
// the atoms of everything inside it.
fp_v2::AtomNameMap layoutTestAtoms()
{
    fp_v2::AtomNameMap atoms;
    for (int i = 0; i < 28; ++i) {
        atoms["dut.a"].push_back("dut.a.n" + std::to_string(i) + "_$lut");
    }
    for (int i = 0; i < 14; ++i) {
        atoms["dut.b"].push_back("dut.b.n" + std::to_string(i) + "_$lut");
    }
    for (int i = 0; i < 3; ++i) {
        const std::string dsp = "dut.b.sub.QL_DSPV2_MULT_" + std::to_string(i);
        atoms["dut.b.sub"].push_back(dsp);
        atoms["dut.b"].push_back(dsp);   // the parent's entry covers the child's atoms
    }
    for (int i = 0; i < 2; ++i) {
        atoms["dut.c"].push_back("dut.c.TDP_ECC36K_" + std::to_string(i));
    }
    return atoms;
}

// The tree row displaying `text`, wherever it sits in the hierarchy.
QModelIndex rowNamed(QTreeView* view, const QString& text)
{
    const QModelIndexList hits = view->model()->match(
        view->model()->index(0, 0), Qt::DisplayRole, text, 1,
        Qt::MatchRecursive | Qt::MatchExactly);
    return hits.isEmpty() ? QModelIndex() : hits.first();
}

QTableWidget* tabTable(const fp_v2::SelectedResourcesWidget* widget, const QString& tabText)
{
    auto* tabs = widget->findChild<QTabWidget*>();
    for (int i = 0; i < tabs->count(); ++i) {
        if (tabs->tabText(i) == tabText) {
            return qobject_cast<QTableWidget*>(tabs->widget(i));
        }
    }
    return nullptr;
}

// The Tiles tab is label/value rows in a fixed order: CLB, DSP, BRAM.
int tableValue(const fp_v2::SelectedResourcesWidget* widget, int row)
{
    return tabTable(widget, "Tiles")->item(row, 1)->text().toInt();
}

// The Atoms tab's rows depend on the selection, so they are read back by cell type.
std::map<std::string, int> atomRows(const fp_v2::SelectedResourcesWidget* widget)
{
    QTableWidget* table = tabTable(widget, "Atoms");
    std::map<std::string, int> rows;
    for (int row = 0; row < table->rowCount(); ++row) {
        rows[table->item(row, 0)->text().toStdString()] = table->item(row, 1)->text().toInt();
    }
    return rows;
}

}  // namespace

TEST(SelectedResources, TallyCountsAtomsByTypeAndRoundsClbUp)
{
    // The arithmetic on its own, with no widget: dsp/bram atoms are one tile each, clb atoms
    // pack many to a tile and round up. Shared with DeviceGrid::requiredResources(), so a
    // change here would move both.
    const fp_v2::ResourceTally empty = fp_v2::tallyResources({}, 14);
    EXPECT_EQ(empty.clbTiles, 0);
    EXPECT_EQ(empty.atoms(), 0);

    const fp_v2::ResourceTally tally = fp_v2::tallyResources(
        {"i.n0_$lut", "i.n1_$lut", "i.n2_sdffre", "i.QL_DSPV2_MULT", "i.TDP_ECC36K"}, 2);
    EXPECT_EQ(tally.clbAtoms, 3);
    EXPECT_EQ(tally.clbTiles, 2) << "3 clb atoms at 2 per tile is 2 tiles, not 1";
    EXPECT_EQ(tally.dsp, 1);
    EXPECT_EQ(tally.bram, 1);
    EXPECT_EQ(tally.atoms(), 5);

    // A zero or negative hint must not divide by zero -- it means "one atom per tile".
    EXPECT_EQ(fp_v2::tallyResources({"i.n0_$lut"}, 0).clbTiles, 1);
}

TEST(SelectedResources, ASimpleDualPortBramCountsAsBram)
{
    // deep_hierarchy's memSys maps to SDP_ECC36K (simple dual port), not TDP_ECC36K.
    const fp_v2::AtomTypeMap types{
        {"dut.memSys.ram0", "SDP_ECC36K_BRAM_A1_X18_B1_X18_A2_X18_B2_X18_split"},
        {"dut.memSys.ram1", "TDP_ECC36K_BRAM_A_X36_B_X36_nonsplit"}};
    const fp_v2::ResourceTally tally =
        fp_v2::tallyResources({"dut.memSys.ram0", "dut.memSys.ram1"}, 14, types);
    EXPECT_EQ(tally.bram, 2);
    EXPECT_EQ(tally.clbAtoms, 0);
}

TEST(SelectedResources, EveryBramCellTypeTheQlfPluginEmitsCountsAsBram)
{
    // The type names ql_bram_types, ql_sdp_bram_types, ql_bramecc_types and
    // ql_sdp_bramecc_types build: a base, BRAM or FIFO mode, then widths and split mode.
    // A FIFO takes a BRAM tile too. The bare base is a cell without MODE_BITS.
    const std::vector<std::string> brams{
        "TDP_ECC36K_BRAM_A1_X18_B1_X18_A2_X18_B2_X18_split",
        "TDP_ECC36K_FIFO_ASYNC_A_X36_B_X36_nonsplit",
        "SDP_ECC36K_BRAM_A_X36_B_X36_nonsplit",
        "SDP_ECC36K_FIFO_SYNC_A1_X9_B1_X9_A2_X9_B2_X9_split",
        "TDP36K_BRAM_A_X18_B_X36_nonsplit",
        "TDP36K_FIFO_SYNC_A1_X18_B1_X18_A2_X18_B2_X18_split",
        "SDP36K_BRAM_A1_X9_B1_X18_A2_X9_B2_X18_split",
        "SDP36K_FIFO_ASYNC_A_X36_B_X36_nonsplit",
        "TDP_ECC36K", "SDP_ECC36K", "TDP36K", "SDP36K"};
    for (const std::string& type : brams) {
        EXPECT_EQ(fp_v2::classifyAtomType("u.mem", type), "bram") << type;
    }

    EXPECT_EQ(fp_v2::classifyAtomType("u.mul", "QL_DSPV2_MULT"), "dsp");
    for (const std::string type : {"$lut", "sdffre", "adder_carry", "TDP36KX", "MY_TDP36K"}) {
        EXPECT_EQ(fp_v2::classifyAtomType("u.x", type), "clb") << type;
    }
}

TEST(SelectedResources, SelectingInstancesTalliesWhatTheyCost)
{
    fp_v2::SynthResourceHierarchyWidget tree(
        fp_v2::SynthResourceHierarchyWidget::Flag::ShowSelectedResources);
    tree.build(fp_v2::NaturalStringSet{"dut.a", "dut.b", "dut.b.sub", "dut.c"});
    tree.setAtomNames(layoutTestAtoms());
    tree.setAtomResources(layoutTestResources());

    auto* view = tree.findChild<QTreeView*>();
    auto* table = tree.findChild<fp_v2::SelectedResourcesWidget*>();
    ASSERT_NE(view, nullptr);
    ASSERT_NE(table, nullptr);

    // Ctrl/Shift have to extend the selection; the tree was single-select before this.
    EXPECT_EQ(view->selectionMode(), QAbstractItemView::ExtendedSelection);

    EXPECT_EQ(tableValue(table, 0), 0) << "nothing selected must read zero, not stale numbers";

    view->selectionModel()->select(rowNamed(view, "a"),
                                   QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    EXPECT_EQ(tableValue(table, 0), 2);   // 28 clb atoms at 14 per tile
    EXPECT_EQ(tableValue(table, 1), 0);
    EXPECT_EQ(tableValue(table, 2), 0);

    view->selectionModel()->select(rowNamed(view, "c"),
                                   QItemSelectionModel::Select | QItemSelectionModel::Rows);
    EXPECT_EQ(tableValue(table, 0), 2);
    EXPECT_EQ(tableValue(table, 2), 2) << "a second selected instance adds its bram";

    view->selectionModel()->clearSelection();
    EXPECT_EQ(tableValue(table, 0), 0);
    EXPECT_EQ(tableValue(table, 2), 0);
}

TEST(SelectedResources, AParentAndItsChildAreNotCountedTwice)
{
    // atomsets.json entries are subtree-inclusive, so summing the selected instances'
    // tallies would charge dut.b.sub's 3 DSPs twice when both rows are selected. The union
    // of their atom sets is what gets tallied, which cannot double count.
    fp_v2::SynthResourceHierarchyWidget tree(
        fp_v2::SynthResourceHierarchyWidget::Flag::ShowSelectedResources);
    tree.build(fp_v2::NaturalStringSet{"dut.a", "dut.b", "dut.b.sub", "dut.c"});
    tree.setAtomNames(layoutTestAtoms());
    tree.setAtomResources(layoutTestResources());

    auto* view = tree.findChild<QTreeView*>();
    auto* table = tree.findChild<fp_v2::SelectedResourcesWidget*>();

    view->selectionModel()->select(rowNamed(view, "b"),
                                   QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    ASSERT_EQ(tableValue(table, 1), 3) << "a parent covers its sub-instance's dsp";
    const int clb = tableValue(table, 0);

    view->selectionModel()->select(rowNamed(view, "sub"),
                                   QItemSelectionModel::Select | QItemSelectionModel::Rows);
    EXPECT_EQ(tableValue(table, 1), 3) << "selecting the child as well must change nothing";
    EXPECT_EQ(tableValue(table, 0), clb);
}

TEST(SelectedResources, CountingBramAndDspRowByRowMatchesTheRootSelection)
{
    // picosoc: the cpu's register file is an array, not a module, so its two BRAMs belong to
    // soc.cpu itself, beside its pcpi_mul child. Counting the rows whose Type lists a bram or
    // dsp, each for its own atoms, has to reach what selecting the root reports.
    const std::vector<std::string> cpuOwn{"soc.cpu.cpuregs.0.0_TDP_ECC36K",
                                          "soc.cpu.cpuregs.1.0_TDP_ECC36K", "soc.cpu.n_$lut"};
    const std::vector<std::string> mul{"soc.cpu.pcpi_mul.m_QL_DSP2_MULT", "soc.cpu.pcpi_mul.n_$lut"};
    const std::vector<std::string> memory{"soc.memory.mem_TDP_ECC36K", "soc.memory.n_$lut"};
    const std::vector<std::string> progmem{"soc.progmem.mem0_TDP_ECC36K",
                                           "soc.progmem.mem1_TDP_ECC36K"};
    const auto join = [](std::initializer_list<std::vector<std::string>> parts) {
        std::vector<std::string> all;
        for (const auto& part : parts) all.insert(all.end(), part.begin(), part.end());
        return all;
    };
    const std::map<std::string, std::vector<std::string>, fp_v2::NaturalLess> atoms{
        {"top", join({cpuOwn, mul, memory, progmem})},
        {"soc", join({cpuOwn, mul, memory, progmem})},
        {"soc.cpu", join({cpuOwn, mul})},
        {"soc.cpu.pcpi_mul", mul},
        {"soc.memory", memory},
        {"soc.progmem", progmem},
    };

    fp_v2::SynthResourceHierarchyWidget tree(
        fp_v2::SynthResourceHierarchyWidget::Flag::ShowSelectedResources);
    tree.setTopInstance("top");
    tree.setAtomNames(atoms);
    tree.build(fp_v2::NaturalStringSet{"top", "soc", "soc.cpu", "soc.cpu.pcpi_mul", "soc.memory",
                                    "soc.progmem"});
    auto* model = tree.findChild<QStandardItemModel*>();
    auto* view = tree.findChild<QTreeView*>();
    auto* table = tree.findChild<fp_v2::SelectedResourcesWidget*>();
    ASSERT_NE(table, nullptr);

    std::map<QString, int> byRows;
    std::function<void(QStandardItem*)> count = [&](QStandardItem* parent) {
        for (int row = 0; row < parent->rowCount(); ++row) {
            QStandardItem* item = parent->child(row, 0);
            if (item->data(kAtomRowRoleForTest).toBool()) continue;
            const std::string path = item->data(kRtlPathRoleForTest).toString().toStdString();
            std::set<std::string> own(atoms.at(path).begin(), atoms.at(path).end());
            for (int c = 0; c < item->rowCount(); ++c) {
                const QString child = item->child(c, 0)->data(kRtlPathRoleForTest).toString();
                if (child.isEmpty()) continue;
                for (const auto& atom : atoms.at(child.toStdString())) own.erase(atom);
            }
            const QString types = parent->child(row, 2)->text();
            for (const QString type : {QString("bram"), QString("dsp")}) {
                if (!types.contains(type)) continue;
                for (const auto& atom : own) byRows[type] += fp_v2::classifyAtomType(atom) == type;
            }
            count(item);
        }
    };
    count(model->invisibleRootItem());

    view->selectionModel()->select(rowNamed(view, "top"),
                                   QItemSelectionModel::Select | QItemSelectionModel::Rows);
    EXPECT_EQ(tableValue(table, 2), 5);
    EXPECT_EQ(byRows["bram"], tableValue(table, 2));
    EXPECT_EQ(byRows["dsp"], tableValue(table, 1));
}

TEST(SynthResourceHierarchy, ParentTypeListsTheWholeSubtree)
{
    // fft256's memSys holds only logic itself and its BRAMs in nested instances: its Type
    // must still say bram.
    const std::vector<std::string> own{"top.mem.n_$lut"};
    const std::vector<std::string> bank{"top.mem.bank.ram_TDP_ECC36K", "top.mem.bank.n_$lut"};
    std::vector<std::string> mem = own;
    mem.insert(mem.end(), bank.begin(), bank.end());
    const std::map<std::string, std::vector<std::string>, fp_v2::NaturalLess> atoms{
        {"top", mem}, {"top.mem", mem}, {"top.mem.bank", bank}};

    fp_v2::SynthResourceHierarchyWidget tree;
    tree.setTopInstance("top");
    tree.setAtomNames(atoms);
    tree.build(fp_v2::NaturalStringSet{"top", "top.mem", "top.mem.bank"});
    auto* model = tree.findChild<QStandardItemModel*>();

    std::map<std::string, QString> typeOf;
    std::function<void(QStandardItem*)> collect = [&](QStandardItem* parent) {
        for (int row = 0; row < parent->rowCount(); ++row) {
            QStandardItem* item = parent->child(row, 0);
            if (item->data(kAtomRowRoleForTest).toBool()) continue;
            typeOf[item->data(kRtlPathRoleForTest).toString().toStdString()] =
                parent->child(row, 2)->text();  // Type
            collect(item);
        }
    };
    collect(model->invisibleRootItem());

    EXPECT_EQ(typeOf["top.mem"], "bram, clb");
    EXPECT_EQ(typeOf["top"], "bram, clb");
    EXPECT_EQ(typeOf["top.mem.bank"], "bram, clb");
}

TEST(SelectedResources, AtomResourcesAreSummedOverTheOutermostEntriesOnly)
{
    // The entries nest, so summing every covered one charges an inner instance twice. Only
    // the outermost covered entries count -- the same rule the atom-set union arrives at.
    const fp_v2::AtomResourceMap resources = layoutTestResources();

    const std::map<std::string, int> parentOnly = fp_v2::tallyAtomResources(resources, {"dut.b"});
    EXPECT_EQ(parentOnly.at("QL_DSPV2_MULT"), 3);
    EXPECT_EQ(parentOnly.at("$lut"), 14);

    const std::map<std::string, int> both =
        fp_v2::tallyAtomResources(resources, {"dut.b", "dut.b.sub"});
    EXPECT_EQ(both, parentOnly) << "selecting a child as well must not add its dsps again";

    // Disjoint selections do add up.
    const std::map<std::string, int> two = fp_v2::tallyAtomResources(resources, {"dut.a", "dut.b"});
    EXPECT_EQ(two.at("$lut"), 42);
    EXPECT_EQ(two.at("QL_DSPV2_MULT"), 3);

    // A scope with no entry of its own is not empty: its descendants' entries are what count.
    const std::map<std::string, int> scope = fp_v2::tallyAtomResources(resources, {"dut"});
    EXPECT_EQ(scope.at("$lut"), 42);
    EXPECT_EQ(scope.at("QL_DSPV2_MULT"), 3);
    EXPECT_EQ(scope.at("TDP_ECC36K_BRAM_A1_X18_B1_X18_A2_X18_B2_X18_split"), 2);

    EXPECT_TRUE(fp_v2::tallyAtomResources(resources, {}).empty());
    // A path that is a string prefix of a real one, but not its ancestor, covers nothing.
    EXPECT_TRUE(fp_v2::tallyAtomResources(resources, {"dut.b_other"}).empty());
}

TEST(SelectedResources, TheAtomsTabNamesCellsAsSynthesisNamedThem)
{
    // Raw netlist names, not friendlier labels: they are what the Atom List column shows and
    // what a user greps the .blif for.
    fp_v2::SynthResourceHierarchyWidget tree(
        fp_v2::SynthResourceHierarchyWidget::Flag::ShowSelectedResources);
    tree.build(fp_v2::NaturalStringSet{"dut.a", "dut.b", "dut.b.sub", "dut.c"});
    tree.setAtomNames(layoutTestAtoms());
    tree.setAtomResources(layoutTestResources());

    auto* view = tree.findChild<QTreeView*>();
    auto* widget = tree.findChild<fp_v2::SelectedResourcesWidget*>();

    // Atoms is what opens: it is the exact figure, not the CLB estimate.
    EXPECT_EQ(tree.findChild<QTabWidget*>()->currentIndex(), 1);
    EXPECT_EQ(tree.findChild<QTabWidget*>()->tabText(1), "Atoms");
    EXPECT_TRUE(atomRows(widget).empty()) << "nothing selected, so no atom rows";

    view->selectionModel()->select(rowNamed(view, "b"),
                                   QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    const std::map<std::string, int> rows = atomRows(widget);
    EXPECT_EQ(rows.at("$lut"), 14);
    EXPECT_EQ(rows.at("QL_DSPV2_MULT"), 3);

    // The two tabs answer for the same selection, so their totals must agree.
    int atomTotal = 0;
    for (const auto& [type, count] : rows) {
        atomTotal += count;
    }
    EXPECT_EQ(atomTotal, 17) << "14 luts and 3 dsps is what dut.b holds";

    // Biggest first, so the row that decides whether this fits needs no scrolling.
    QTableWidget* table = tabTable(widget, "Atoms");
    ASSERT_EQ(table->rowCount(), 2);
    EXPECT_EQ(table->item(0, 0)->text(), "$lut");
    EXPECT_EQ(table->item(1, 0)->text(), "QL_DSPV2_MULT");

    view->selectionModel()->clearSelection();
    EXPECT_TRUE(atomRows(widget).empty()) << "clearing the selection empties the tab";
}

TEST(SelectedResources, ThePartitionTreeDoesNotGetTheTable)
{
    // The right-hand tree shows what one partition already holds, and the partitions table
    // reports that partition's cost. A second answer to the same question in the same panel
    // is a second thing to keep in step.
    fp_v2::SynthResourceHierarchyWidget partitionTree(
        fp_v2::SynthResourceHierarchyWidget::Flag::ShowOnlyCheckedItems |
        fp_v2::SynthResourceHierarchyWidget::Flag::HidePartitionsColumn);

    EXPECT_EQ(partitionTree.findChild<fp_v2::SelectedResourcesWidget*>(), nullptr);
    EXPECT_NE(partitionTree.findChild<QTreeView*>()->selectionMode(),
              QAbstractItemView::ExtendedSelection);
}

// [aurora2#1725] Splitter sizing. The three panes share one window, so width one pane keeps
// is width the others cannot have -- and on a 1366-wide screen the floors added up to more
// than the window, leaving the hierarchy pane 134px and no way to widen it. These pin that
// none of them holds width back, and that they still open in the intended proportions.

namespace {

// The panel paints its grid as soon as it is shown, so it needs a device and a netlist to
// paint -- showing an empty one crashes in the grid's paint path.
void prepare(fp_v2::FloorPlanningWidget& panel, int windowWidth)
{
    panel.loadNetList(fp_v2::NaturalStringSet{"dut.tri.el0.sub2", "dut.tri.el1", "top"});
    panel.setDeviceGridDescriptor(genTestDescriptor());
    panel.resize(windowWidth, 768);
    panel.show();
    qApp->processEvents();
}

}  // namespace

TEST(FloorPlanningLayout, NoPaneHoldsWidthTheOthersCannotBorrow)
{
    fp_v2::FloorPlanningWidget panel(QStringLiteral("layout-test"));
    prepare(panel, 1366);

    auto* splitter = panel.findChild<QSplitter*>();
    ASSERT_NE(splitter, nullptr);
    ASSERT_EQ(splitter->count(), 3);

    // The whole panel used to need 1049px before it could be laid out at all: 628 of it the
    // toolbar above the grid, 306 the partitions table's minimum width. A 1024-wide screen
    // could not show it.
    EXPECT_LT(splitter->minimumSizeHint().width(), 400)
        << "the panel cannot be opened on a low-resolution screen";
    for (int pane = 0; pane < splitter->count(); ++pane) {
        EXPECT_LT(splitter->widget(pane)->minimumSizeHint().width(), 150)
            << "pane " << pane << " holds width the other two cannot borrow";
    }

    // Widen the hierarchy pane at the device pane's expense -- the gesture that did not work.
    splitter->setSizes({900, 200, 266});
    qApp->processEvents();
    EXPECT_GE(splitter->sizes().at(0), 880);
    EXPECT_LT(splitter->sizes().at(1), 300);
}

TEST(FloorPlanningLayout, EveryToolbarControlCanFoldIntoTheExtensionMenu)
{
    // See FloorPlanningWidget.cpp's own comment on why every control here must be a plain
    // QAction: a widget added through addWidget() cannot appear in the extension menu, so it
    // would simply vanish when the toolbar runs out of room. The blank stretch is the one
    // exception, and it is never meant to appear in the menu.
    fp_v2::FloorPlanningWidget panel(QStringLiteral("layout-test"));
    prepare(panel, 1366);

    auto* toolBar = panel.findChild<QToolBar*>();
    ASSERT_NE(toolBar, nullptr);
    ASSERT_GT(toolBar->actions().size(), 10);

    for (QAction* action : toolBar->actions()) {
        if (action->isSeparator()) {
            continue;
        }
        QWidget* widget = toolBar->widgetForAction(action);
        const bool isStretch = (qobject_cast<QWidgetAction*>(action) != nullptr) &&
                               (widget != nullptr) &&
                               widget->sizePolicy().horizontalPolicy() == QSizePolicy::Expanding;
        EXPECT_TRUE(qobject_cast<QWidgetAction*>(action) == nullptr || isStretch)
            << "'" << action->text().toStdString()
            << "' is a widget on the toolbar, so it disappears instead of folding into the "
               "extension menu when the pane is dragged narrow";
    }
}

TEST(FloorPlanningLayout, PanesOpenInAOneTwoOneSplit)
{
    // See FloorPlanningWidget.cpp's own comment on applyInitialSplitterSizes(): without it,
    // the proportions the old pane minimums used to hold up by accident are gone.
    fp_v2::FloorPlanningWidget panel(QStringLiteral("layout-test"));
    prepare(panel, 1366);

    auto* splitter = panel.findChild<QSplitter*>();
    ASSERT_NE(splitter, nullptr);
    const QList<int> sizes = splitter->sizes();
    ASSERT_EQ(sizes.size(), 3);

    EXPECT_GT(sizes.at(1), sizes.at(0)) << "the device grid must be the widest pane";
    EXPECT_GT(sizes.at(1), sizes.at(2)) << "the device grid must be the widest pane";
    EXPECT_NEAR(sizes.at(1), 2 * sizes.at(0), 40);

    // The partitions pane opens wide enough for its columns, which is why it has a size hint
    // at all -- that used to be a minimum, and the columns fell outside the pane without it.
    EXPECT_GE(sizes.at(2), splitter->widget(2)->sizeHint().width());
}

// [aurora2#1725 stage P7] Header tooltips are set through horizontalHeaderItem(), which is
// null unless setHorizontalHeaderLabels() created the items. The guard around it means a
// null there would silently leave every header bare -- compiling fine and doing nothing.
TEST(PartitionsListWidget, EveryResourceColumnHeaderExplainsItself)
{
    fp_v2::PartitionsListWidget widget;
    auto* table = widget.findChild<QTableWidget*>();
    ASSERT_NE(table, nullptr);
    ASSERT_EQ(table->columnCount(), 6);

    // Name needs no explanation, and Remove (5) is an icon button; the four resource
    // columns in between do.
    for (int column = 1; column < 5; ++column) {
        auto* header = table->horizontalHeaderItem(column);
        ASSERT_NE(header, nullptr) << "column " << column << " has no header item";
        EXPECT_FALSE(header->toolTip().isEmpty())
            << "column " << column << " (" << header->text().toStdString()
            << ") has no tooltip";
    }

    // The measured column must not be mistaken for another estimate.
    EXPECT_TRUE(table->horizontalHeaderItem(4)->toolTip().contains("ACTUALLY"));
    EXPECT_TRUE(table->horizontalHeaderItem(4)->text() == "Placed");
}

// Lines from picosoc_regions' failed pack on 2026-11-09: VPR retries, and only its last
// attempt says how many blocks the partition really needs.
namespace {

const char* kOverfullPackLog = R"(Begin packing 'picosoc_regions_post_synth.blif'.
A partition including the following regions has been assigned 7 blocks of type clb, but only has 4 tiles of that type
	Region (10, 20, 0) to (10, 37, 0) st -1 
	Region (11, 34, 0) to (11, 37, 0) st -1 
A partition including the following regions has been assigned 3 blocks of type clb, but only has 2 tiles of that type
	Region (2, 2, 0) to (3, 2, 0) st -1 
Floorplan regions are overfull: trying to pack again using cluster attraction groups. 
A partition including the following regions has been assigned 5 blocks of type clb, but only has 4 tiles of that type
	Region (10, 20, 0) to (10, 37, 0) st -1 
	Region (11, 34, 0) to (11, 37, 0) st -1 
Floorplan regions are overfull: trying to pack again with more attraction groups exploration and higher pull. 
Error 1: 
Type: Other
Message: Failed to find pack clusters densely enough to fit in the designated floorplan regions.
A partition including the following regions has been assigned 5 blocks of type clb, but only has 4 tiles of that type
	Region (10, 20, 0) to (10, 37, 0) st -1 
	Region (11, 34, 0) to (11, 37, 0) st -1 
)";

const char* kOverfullConstraints = R"(<vpr_constraints tool_name="vpr">
    <partition_list>
        <partition name="p_mul">
            <add_atom name_pattern="^soc\.cpu(\..*)?$" is_regex="true"/>
            <add_region x_low="2" x_high="3" y_low="2" y_high="2" subtile="-1"/>
        </partition>
        <partition name="p_brams">
            <add_atom name_pattern="^soc\.memory(\..*)?$" is_regex="true"/>
            <add_region x_low="10" x_high="10" y_low="20" y_high="37" subtile="-1"/>
            <add_region x_low="11" x_high="11" y_low="34" y_high="37" subtile="-1"/>
        </partition>
    </partition_list>
</vpr_constraints>
)";

}  // namespace

TEST(PackOverflow, NamesThePartitionVprCouldNotFit)
{
    const std::vector<fp_v2::PackOverflow> found =
        fp_v2::findPackOverflows(kOverfullPackLog, kOverfullConstraints);
    ASSERT_EQ(found.size(), 1u) << "p_mul was overfull only in an earlier attempt";
    EXPECT_EQ(found[0].partition, "p_brams");
    EXPECT_EQ(found[0].tileType, "clb");
    EXPECT_EQ(found[0].assigned, 5) << "the last attempt's count, not the first one's 7";
    EXPECT_EQ(found[0].available, 4);
}

TEST(PackOverflow, TheMessageSaysWhichPartitionToExtend)
{
    const fp_v2::PackOverflow overflow{"p_brams", "clb", 5, 4, {}};
    EXPECT_EQ(fp_v2::packOverflowMessage(overflow),
              "Partition 'p_brams' packs into 5 clb blocks but its regions have only 4 clb "
              "tiles. Give it at least 5, plus spare tiles for placement.");
}

TEST(PackOverflow, RegionsInNoPartitionAreListedInstead)
{
    const std::vector<fp_v2::PackOverflow> found =
        fp_v2::findPackOverflows(kOverfullPackLog, "<vpr_constraints/>");
    ASSERT_EQ(found.size(), 1u);
    EXPECT_EQ(found[0].partition, "");
    EXPECT_EQ(fp_v2::packOverflowMessage(found[0]),
              "Partition with regions (10,20):(10,37) (11,34):(11,37) packs into 5 clb blocks "
              "but its regions have only 4 clb tiles. Give it at least 5, plus spare tiles for "
              "placement.");
}

TEST(PackOverflow, ALogWithoutOverfullRegionsFindsNothing)
{
    EXPECT_TRUE(fp_v2::findPackOverflows("Begin packing.\nVPR succeeded\n", kOverfullConstraints)
                    .empty());
}

TEST(PackOverflow, TheNoteExplainsWhyTheCheckCouldNotTell)
{
    const std::string note = fp_v2::packOverflowNote();
    EXPECT_NE(note.find("Note:"), std::string::npos);
    EXPECT_NE(note.find("atoms"), std::string::npos);
    EXPECT_NE(note.find("pins"), std::string::npos);
    EXPECT_NE(note.find("carry"), std::string::npos) << "why placement needs spare tiles";
}

// picosoc_regions' failed placement on 2026-11-09, with p_brams given exactly the 5 clb
// tiles packing asked for: the cluster mixes 18 free cpu atoms with one of p_brams'.
namespace {

const char* kUnplacedLog = R"(## Initial Placement
Initial placement iteration 0 has finished with 2 unplaced blocks
Block soc.cpu.early (# 7) of type clb could not be placed during initial placement iteration 0
Block soc.cpu.mem_la_addr[13] (# 135) of type clb could not be placed during initial placement iteration 0
Initial placement iteration 1 has finished with 1 unplaced blocks
Block soc.cpu.mem_la_addr[13] (# 135) of type clb could not be placed during initial placement iteration 1
Error 1: 
Message: 1 blocks could not be placed during initial placement; no spaces were available for them on the grid.
)";

const char* kUnplacedNet = R"(<block name="picosoc_regions_post_synth.net" instance="FPGA_packed_netlist[0]">
    <block name="soc.cpu.mem_la_addr[13]" instance="clb[135]" mode="default">
        <block name="soc.cpu.mem_la_addr[13]" instance="fle[0]">
            <block name="soc.cpu.mem_la_addr[13]" instance="lut[0]"/>
        </block>
        <block name="open" instance="fle[1]"/>
        <block name="soc.progmem.o_ready_dffre_Q_D_$lut_Y_A_$lut_A_A_1" instance="fle[2]"/>
    </block>
    <block name="soc.cpu.early" instance="clb[7]" mode="default">
        <block name="soc.cpu.early" instance="fle[0]"/>
    </block>
</block>
)";

const char* kUnplacedConstraints = R"(<vpr_constraints tool_name="vpr">
    <partition_list>
        <partition name="p_brams">
            <add_atom name_pattern="^soc\.memory(\..*)?$" is_regex="true"/>
            <add_atom name_pattern="^soc\.progmem(\..*)?$" is_regex="true"/>
            <add_region x_low="11" x_high="11" y_low="33" y_high="37" subtile="-1"/>
        </partition>
        <partition name="p_cpu">
            <add_atom name_pattern="soc.cpu.mem_la_addr[13]"/>
            <add_region x_low="2" x_high="9" y_low="2" y_high="13" subtile="-1"/>
        </partition>
    </partition_list>
</vpr_constraints>
)";

}  // namespace

TEST(PackOverflow, NamesThePartitionOfABlockVprCouldNotPlace)
{
    const std::vector<fp_v2::UnplacedBlock> found =
        fp_v2::findUnplacedBlocks(kUnplacedLog, kUnplacedNet, kUnplacedConstraints);
    ASSERT_EQ(found.size(), 1u) << "soc.cpu.early was placed on the last iteration";
    EXPECT_EQ(found[0].block, "soc.cpu.mem_la_addr[13]");
    EXPECT_EQ(found[0].tileType, "clb");
    EXPECT_EQ(found[0].partitions, (std::vector<std::string>{"p_brams", "p_cpu"}))
        << "a regex and a literal both pin this cluster";
    EXPECT_EQ(fp_v2::unplacedBlockMessage(found[0]),
              "Block 'soc.cpu.mem_la_addr[13]' of partition 'p_brams', 'p_cpu' found no free clb "
              "tile in its regions. Extend its regions.");
}

TEST(PackOverflow, ABlockInNoPartitionIsStillReported)
{
    const std::vector<fp_v2::UnplacedBlock> found =
        fp_v2::findUnplacedBlocks(kUnplacedLog, kUnplacedNet, "<vpr_constraints/>");
    ASSERT_EQ(found.size(), 1u);
    EXPECT_TRUE(found[0].partitions.empty());
    EXPECT_EQ(fp_v2::unplacedBlockMessage(found[0]),
              "Block 'soc.cpu.mem_la_addr[13]' of type clb found no free tile.");
}

TEST(PackOverflow, APlacedDesignHasNoUnplacedBlocks)
{
    EXPECT_TRUE(fp_v2::findUnplacedBlocks("## Initial Placement\nVPR succeeded\n", kUnplacedNet,
                                       kUnplacedConstraints)
                    .empty());
}

namespace {

constexpr int kExplanationRoleForTest = Qt::UserRole + 102;
// Mirrors the widget's private Column::Why.
constexpr int kWhyColumnForTest = 4;

QStandardItem* whyCellOf(QStandardItemModel* model, const QString& name)
{
    QStandardItem* top = model->invisibleRootItem()->child(0, 0);
    for (int row = 0; row < top->rowCount(); ++row) {
        if (top->child(row, 0) && top->child(row, 0)->text() == name)
            return top->child(row, kWhyColumnForTest);
    }
    return nullptr;
}

}  // namespace

TEST(SynthResourceHierarchyTree, ACompleteRowShowsItsNoteAsTheTooltip)
{
    // murax: flop system_cpu._zz_143 goes with systemDebugger_1, as its scopename says.
    const std::string note = "1 cell named under system_cpu is placed with systemDebugger_1, "
                             "as Yosys's scope record (scopename) says";
    fp_v2::SynthResourceHierarchyWidget widget;
    widget.setTopInstance("Murax");
    widget.setInstanceVerdicts({{"system_cpu", fp_v2::InstanceVerdict{"complete", "", {note}}}});
    widget.build(fp_v2::NaturalStringSet{"Murax", "system_cpu"});

    auto* model = widget.findChild<QStandardItemModel*>();
    ASSERT_NE(model, nullptr);
    QStandardItem* cpu = childNamed(model->invisibleRootItem()->child(0, 0), "system_cpu");
    ASSERT_NE(cpu, nullptr);
    EXPECT_TRUE(cpu->toolTip().contains(QString::fromStdString(note)))
        << cpu->toolTip().toStdString();
    QStandardItem* why = whyCellOf(model, "system_cpu");
    ASSERT_NE(why, nullptr);
    EXPECT_TRUE(why->text().isEmpty());
}

TEST(SynthResourceHierarchyTree, APartialRowsTooltipNamesTheFailedCheck)
{
    fp_v2::SynthResourceHierarchyWidget widget;
    widget.setTopInstance("top");
    widget.setInstanceVerdicts(
        {{"core", fp_v2::InstanceVerdict{"partial", "1 net(s) whose hierarchy name (hdlname) says another instance", {}}}});
    widget.build(fp_v2::NaturalStringSet{"top", "core"});

    auto* model = widget.findChild<QStandardItemModel*>();
    ASSERT_NE(model, nullptr);
    QStandardItem* core = childNamed(model->invisibleRootItem()->child(0, 0), "core");
    ASSERT_NE(core, nullptr);
    EXPECT_TRUE(core->toolTip().contains("hierarchy name (hdlname)"))
        << core->toolTip().toStdString();
    QStandardItem* why = whyCellOf(model, "core");
    ASSERT_NE(why, nullptr);
    EXPECT_EQ(why->text(), "?");
    EXPECT_TRUE(why->data(kExplanationRoleForTest).toString().contains("hierarchy name (hdlname)"));
}

// [aurora2#1725] Mouse modes of the device grid, matching the VPR viewer: the left button pans
// unless "+" (Add region) is checked or it starts on a region handle; one "+" draws one region.
namespace {

void sendMouse(QWidget* widget, QEvent::Type type, const QPointF& pos, Qt::MouseButton button,
               Qt::MouseButtons buttons)
{
    QMouseEvent event(type, pos, widget->mapToGlobal(pos.toPoint()), button, buttons,
                      Qt::NoModifier);
    QCoreApplication::sendEvent(widget, &event);
}

void leftDrag(QWidget* widget, const QPointF& from, const QPointF& to)
{
    sendMouse(widget, QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
    sendMouse(widget, QEvent::MouseMove, (from + to) / 2, Qt::NoButton, Qt::LeftButton);
    sendMouse(widget, QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
    sendMouse(widget, QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
}

// Never shown, so the view stays at scale 1 with no pan: screen and world coordinates agree.
struct GridFixture {
    fp_v2::DeviceGridWidget grid;
    fp_v2::DeviceGrid geometry{genTestDescriptor()};
    std::map<int, fp_v2::PartitionPtr> partitions;

    GridFixture()
    {
        grid.resize(2000, 2000);
        grid.constructTiles(genTestDescriptor());
        QObject::connect(&grid, &fp_v2::DeviceGridWidget::partitionsChanged,
                         [this](const std::map<int, fp_v2::PartitionPtr>& p) { partitions = p; });
    }
    QPointF tileCenter(int col, int row) const
    {
        return geometry.tiles().at(fp_v2::Tile::Index{col, row})->rect().center();
    }
    std::size_t regionCount() const
    {
        std::size_t count = 0;
        for (const auto& [id, partition] : partitions) count += partition->regions().size();
        return count;
    }
};

}  // namespace

TEST(DeviceGridMouse, ALeftDragPansAndDrawsNothing)
{
    GridFixture f;
    f.grid.createNewPartition("p1");
    leftDrag(&f.grid, f.tileCenter(2, 2), f.tileCenter(5, 5));
    EXPECT_EQ(f.regionCount(), 0u);
}

TEST(DeviceGridMouse, AddRegionDrawsOneRegionThenSwitchesOff)
{
    GridFixture f;
    f.grid.createNewPartition("p1");
    QSignalSpy drawn(&f.grid, &fp_v2::DeviceGridWidget::regionDrawn);

    f.grid.setDrawRegionMode(true);
    leftDrag(&f.grid, f.tileCenter(2, 2), f.tileCenter(5, 5));
    EXPECT_EQ(f.regionCount(), 1u);
    EXPECT_EQ(drawn.count(), 1);
    EXPECT_FALSE(f.grid.isDrawRegionModeActive());

    leftDrag(&f.grid, f.tileCenter(2, 8), f.tileCenter(5, 10));
    EXPECT_EQ(f.regionCount(), 1u) << "a second region needs a second press of +";
}

// U-003: tileRect gives the pixels gui_fp_tile_pos reports. A drag from just
// outside tile (2,2) to just outside tile (4,4), after a zoom-fit, draws a
// region of exactly those tiles.
TEST(DeviceGridMouse, ADragAroundTileRectsDrawsThoseTiles)
{
    GridFixture f;
    f.grid.createNewPartition("p1");
    f.grid.zoomFit();
    f.grid.setDrawRegionMode(true);
    const QRect bottomLeft = f.grid.tileRect(2, 2);
    const QRect topRight = f.grid.tileRect(4, 4);
    leftDrag(&f.grid, QPointF(bottomLeft.left() - 1, bottomLeft.bottom() + 1),
             QPointF(topRight.right() + 1, topRight.top() - 1));
    ASSERT_EQ(f.regionCount(), 1u);
    const fp_v2::RegionPtr region = f.partitions.begin()->second->regions().begin()->second;
    EXPECT_TRUE(region->bottomLeftTileIndex() == (fp_v2::Tile::Index{2, 2}));
    EXPECT_TRUE(region->topRightTileIndex() == (fp_v2::Tile::Index{4, 4}));
}

TEST(DeviceGridMouse, AStrayClickInAddRegionModeKeepsTheMode)
{
    GridFixture f;
    f.grid.createNewPartition("p1");
    f.grid.setDrawRegionMode(true);
    const QPointF at = f.tileCenter(2, 2);
    sendMouse(&f.grid, QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
    sendMouse(&f.grid, QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton);
    EXPECT_EQ(f.regionCount(), 0u);
    EXPECT_TRUE(f.grid.isDrawRegionModeActive());
}

TEST(DeviceGridMouse, ADiscardedRegionKeepsAddRegionOn)
{
    // A drag too small to cover a tile draws nothing, so "+" must stay armed for a retry.
    GridFixture f;
    f.grid.createNewPartition("p1");
    QSignalSpy drawn(&f.grid, &fp_v2::DeviceGridWidget::regionDrawn);
    f.grid.setDrawRegionMode(true);
    const QPointF at = f.tileCenter(2, 2);
    leftDrag(&f.grid, at, at + QPointF(8, 8));
    EXPECT_EQ(f.regionCount(), 0u);
    EXPECT_EQ(drawn.count(), 0);
    EXPECT_TRUE(f.grid.isDrawRegionModeActive());
}

TEST(DeviceGridMouse, AddRegionWithNoPartitionCreatesOneAndDraws)
{
    GridFixture f;
    QObject::connect(&f.grid, &fp_v2::DeviceGridWidget::createFirstPartitionRequested, &f.grid,
                     [&f] { f.grid.createNewPartition(); });
    f.grid.setDrawRegionMode(true);
    leftDrag(&f.grid, f.tileCenter(2, 2), f.tileCenter(5, 5));
    EXPECT_EQ(f.partitions.size(), 1u);
    EXPECT_EQ(f.regionCount(), 1u);
}

TEST(DeviceGridMouse, ACornerHandleResizesWithoutAddRegion)
{
    GridFixture f;
    f.grid.createNewPartition("p1");
    f.grid.setDrawRegionMode(true);
    leftDrag(&f.grid, f.tileCenter(2, 2), f.tileCenter(5, 5));
    ASSERT_EQ(f.regionCount(), 1u);
    const fp_v2::RegionPtr region = f.partitions.begin()->second->regions().begin()->second;
    const QRectF before = region->rect().normalized();

    // A click on the body selects the region; its handles then take the drag from panning.
    const QPointF body = before.center() + QPointF(before.width() / 4, before.height() / 4);
    sendMouse(&f.grid, QEvent::MouseButtonPress, body, Qt::LeftButton, Qt::LeftButton);
    sendMouse(&f.grid, QEvent::MouseButtonRelease, body, Qt::LeftButton, Qt::NoButton);
    EXPECT_TRUE(f.grid.hasSelectedRegion());

    const QPointF corner = before.bottomRight() - QPointF(1, 1);
    leftDrag(&f.grid, corner, corner + QPointF(2 * before.width(), 0));
    EXPECT_GT(region->rect().normalized().width(), before.width());
}

TEST(FloorPlanningLayout, AddRegionSitsBeforeRemoveRegionAndStartsOff)
{
    fp_v2::FloorPlanningWidget panel(QStringLiteral("layout-test"));
    prepare(panel, 1366);
    auto* toolBar = panel.findChild<QToolBar*>();
    ASSERT_NE(toolBar, nullptr);

    QAction* add = nullptr;
    QAction* next = nullptr;
    const QList<QAction*> actions = toolBar->actions();
    for (int i = 0; i + 1 < actions.size(); ++i) {
        if (actions[i]->text() == "Add region") {
            add = actions[i];
            next = actions[i + 1];
        }
    }
    ASSERT_NE(add, nullptr);
    EXPECT_EQ(next->text(), "Remove selected region");
    EXPECT_TRUE(add->isCheckable());
    EXPECT_FALSE(add->isChecked());

    auto* grid = panel.findChild<fp_v2::DeviceGridWidget*>();
    ASSERT_NE(grid, nullptr);
    add->setChecked(true);
    EXPECT_TRUE(grid->isDrawRegionModeActive());
    emit grid->regionDrawn();
    EXPECT_FALSE(add->isChecked()) << "one press of + draws one region";

    add->setChecked(true);
    QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QCoreApplication::sendEvent(&panel, &escape);
    EXPECT_FALSE(add->isChecked());
    EXPECT_FALSE(grid->isDrawRegionModeActive());
}


TEST(SynthResourceHierarchyTree, CopyTakesTheTextOfTheCellUnderTheMouse)
{
    fp_v2::SynthResourceHierarchyWidget widget;
    widget.setTopInstance("top");
    widget.setAtomNames({{"core", {"core.bram"}}});
    widget.setAtomTypes({{"core.bram", "TDP36K"}});
    widget.build(fp_v2::NaturalStringSet{"top", "core"});

    auto* model = widget.findChild<QStandardItemModel*>();
    ASSERT_NE(model, nullptr);
    QStandardItem* coreItem = childNamed(model->invisibleRootItem()->child(0, 0), "core");
    ASSERT_NE(coreItem, nullptr);
    const QModelIndex name = coreItem->index();
    EXPECT_EQ(widget.copyText(name), QString("core"));
    EXPECT_EQ(widget.copyText(name.siblingAtColumn(1)), QString("core.bram"));
    EXPECT_EQ(widget.copyText(name.siblingAtColumn(2)), QString("bram"));
    EXPECT_EQ(widget.copyText(QModelIndex()), QString());
}

// Review U1: the batch checker builds its own DeviceGrid in the same process as an open panel.
// Loading a .qdc into that grid must not reset the panel's ID counters or its netlist data.
TEST(FloorplanContext, AnotherGridLeavesThePanelsStateAlone)
{
    fp_v2::DeviceGrid panel(genTestDescriptor());
    panel.addPartition(std::make_shared<fp_v2::Partition>(panel.context(), "p0"));
    panel.addPartition(std::make_shared<fp_v2::Partition>(panel.context(), "p1"));
    panel.context()->setAtomsPerTile(10);

    fp_v2::DeviceGrid batch(genTestDescriptor());
    fp_v2::QdcSerializer qdc;
    qdc.load(batch, std::vector<std::string>{"set_region dut.i_a clb(2,2):clb(4,4) b0"});
    batch.context()->setAtomsPerTile(20);
    ASSERT_EQ(batch.partitions().size(), 1u);

    panel.addPartition(std::make_shared<fp_v2::Partition>(panel.context(), "p2"));
    ASSERT_EQ(panel.partitions().size(), 3u) << "a reused ID replaces a partition silently";
    EXPECT_EQ(panel.partition(2)->name(), "p2");
    EXPECT_EQ(panel.context()->atomsPerTile, 10);
}

TEST(FloorplanRefresh, ATableForAnotherNetlistIsReloadedWhateverTheTier)
{
    const std::string table = R"({"schema_version": 2, "top": "top", "atoms": [], )";
    const auto before = writeQdc("fp_refresh_before", table + R"("netlist_sha256": "aaa"})");
    const auto after = writeQdc("fp_refresh_after", table + R"("netlist_sha256": "bbb"})");

    fp_v2::OwnerTable loaded;
    std::string error;
    ASSERT_TRUE(fp_v2::loadOwnerTable(before, loaded, error)) << error;
    const std::string loadedSha256 = loaded.netlistSha256;
    EXPECT_EQ(loadedSha256, "aaa");
    const std::string diskSha256 = fp_v2::readNetlistSha256(after);
    EXPECT_EQ(diskSha256, "bbb");

    EXPECT_TRUE(fp_v2::floorplanReloadNeeded(2, loadedSha256, 1, diskSha256))
        << "a re-synthesised netlist must not wait for a better tier";
    EXPECT_TRUE(fp_v2::floorplanReloadNeeded(1, loadedSha256, 1, diskSha256));
    EXPECT_FALSE(fp_v2::floorplanReloadNeeded(1, loadedSha256, 1, loadedSha256));
    EXPECT_TRUE(fp_v2::floorplanReloadNeeded(1, loadedSha256, 2, loadedSha256));
    EXPECT_EQ(fp_v2::readNetlistSha256(std::filesystem::temp_directory_path() / "fp_no_such.json"),
              "");
}

TEST(FloorplanRefresh, ARefusedSaveKeepsThePartitionAndSaysWhy)
{
    fp_v2::FloorPlanningWidget panel(QStringLiteral("refresh-test"));
    prepare(panel, 1366);
    auto* grid = panel.findChild<fp_v2::DeviceGridWidget*>();
    ASSERT_NE(grid, nullptr);
    grid->createNewPartition("p_invalid");  // no elements, no region: an error
    ASSERT_TRUE(panel.hasUnsavedChanges());

    QString reason;
    QTimer::singleShot(0, [&reason]() {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            reason = box->text();
            box->close();
        }
    });
    EXPECT_FALSE(panel.saveUnsavedChanges());
    EXPECT_TRUE(panel.hasUnsavedChanges());
    EXPECT_TRUE(reason.contains("errors")) << reason.toStdString();

    auto* list = panel.findChild<fp_v2::PartitionsListWidget*>();
    ASSERT_NE(list, nullptr);
    auto* table = list->findChild<QTableWidget*>();
    ASSERT_NE(table, nullptr);
    EXPECT_FALSE(table->findItems("p_invalid", Qt::MatchExactly).isEmpty());
}

TEST(FloorplanClose, WithErrorsTheOnlyChoicesAreDiscardOrCancel)
{
    fp_v2::FloorPlanningWidget panel(QStringLiteral("close-test"));
    prepare(panel, 1366);
    EXPECT_TRUE(panel.confirmClose()) << "nothing unsaved, nothing to ask";

    auto* grid = panel.findChild<fp_v2::DeviceGridWidget*>();
    ASSERT_NE(grid, nullptr);
    grid->createNewPartition("p_invalid");  // no elements, no region: an error
    ASSERT_TRUE(panel.hasUnsavedChanges());

    auto answer = [](QMessageBox::StandardButton button, QMessageBox::StandardButtons& shown) {
        QTimer::singleShot(0, [button, &shown]() {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                shown = box->standardButtons();
                box->button(button)->click();
            }
        });
    };
    QMessageBox::StandardButtons shown;
    answer(QMessageBox::Cancel, shown);
    EXPECT_FALSE(panel.confirmClose());
    EXPECT_EQ(shown, QMessageBox::Discard | QMessageBox::Cancel) << "no save while errors block it";
    EXPECT_TRUE(panel.hasUnsavedChanges());

    answer(QMessageBox::Discard, shown);
    EXPECT_TRUE(panel.confirmClose());
    EXPECT_FALSE(panel.hasUnsavedChanges());
}

namespace {

struct ArrayTree {
    fp_v2::SynthResourceHierarchyWidget widget;
    fp_v2::PartitionPtr partition =
        std::make_shared<fp_v2::Partition>(std::make_shared<fp_v2::FloorplanContext>(), "p");
    QStandardItem* root = nullptr;

    explicit ArrayTree(const std::vector<std::string>& initialElements = {})
    {
        widget.setTopInstance("top");
        widget.build(fp_v2::NaturalStringSet{"top", "u[0]", "u[1]", "core", "core.a", "core.b"});
        for (const std::string& path: initialElements) {
            partition->addElement(fp_v2::HierarhyElement{path, false});
        }
        widget.onPartitionsChanged({{0, partition}});
        widget.selectPartition(partition);
        root = widget.findChild<QStandardItemModel*>()->invisibleRootItem();
    }

    std::set<std::string> paths() const
    {
        std::set<std::string> result;
        for (const fp_v2::HierarhyElement& element: partition->elements()) {
            result.insert(element.path);
        }
        return result;
    }
};

}  // namespace

TEST(SynthResourceHierarchyTree, TickingEveryArrayElementWritesEachElement)
{
    ArrayTree tree;
    itemWithPath(tree.root, "u[0]")->setCheckState(Qt::Checked);
    itemWithPath(tree.root, "u[1]")->setCheckState(Qt::Checked);
    EXPECT_EQ(tree.paths(), (std::set<std::string>{"u[0]", "u[1]"}));
    EXPECT_EQ(itemWithPath(tree.root, "u")->checkState(), Qt::Checked);

    itemWithPath(tree.root, "u")->setCheckState(Qt::Unchecked);
    itemWithPath(tree.root, "u")->setCheckState(Qt::Checked);
    EXPECT_EQ(tree.paths(), (std::set<std::string>{"u[0]", "u[1]"}))
        << "the array group is not an instance; no .qdc may name it";
}

TEST(SynthResourceHierarchyTree, TickingEveryChildWritesTheChildrenNotTheParent)
{
    ArrayTree tree;
    itemWithPath(tree.root, "core.a")->setCheckState(Qt::Checked);
    itemWithPath(tree.root, "core.b")->setCheckState(Qt::Checked);
    EXPECT_EQ(tree.paths(), (std::set<std::string>{"core.a", "core.b"}));
    EXPECT_EQ(itemWithPath(tree.root, "core")->checkState(), Qt::PartiallyChecked);

    itemWithPath(tree.root, "core")->setCheckState(Qt::Checked);
    EXPECT_EQ(tree.paths(), (std::set<std::string>{"core"}));
}

TEST(SynthResourceHierarchyTree, ANameNotInTheTreeSurvivesTheNextTick)
{
    ArrayTree tree({"core.a", "dut.a.n0_$lut_Y", "gone[*].*"});
    itemWithPath(tree.root, "core.b")->setCheckState(Qt::Checked);
    EXPECT_EQ(tree.paths(),
              (std::set<std::string>{"core.a", "core.b", "dut.a.n0_$lut_Y", "gone[*].*"}));

    itemWithPath(tree.root, "core.a")->setCheckState(Qt::Unchecked);
    EXPECT_EQ(tree.paths(), (std::set<std::string>{"core.b", "dut.a.n0_$lut_Y", "gone[*].*"}));
}

namespace {

struct CheckerProject {
    QTemporaryDir dir;
    std::filesystem::path root{dir.path().toStdString()};
    std::filesystem::path qdc = root / "proj.qdc";
    std::filesystem::path layout = root / "device_layout.json";

    CheckerProject()
    {
        std::ofstream(layout) << R"({"array_x": 30, "array_y": 30, "dsp_size": "1x3",
            "bram_size": "1x6", "dsp_cols": "6,19", "bram_cols": "12,25"})";
        std::ofstream(qdc) << "set_region $false clb(2,2):clb(4,4) p1\n";
        writeTable(R"({"schema_version": 2, "netlist_sha256": "a", "top": "top",
            "instances": [{"path": ["core"], "module": "core"}], "atoms": []})");
    }

    void writeTable(const std::string& content) const
    {
        std::ofstream(fp_v2::floorplanningArtifact(root, "proj", "atomsets.json")) << content;
    }

    fp_v2::DeviceGrid::Issues check() const
    {
        fp_v2::DeviceGrid::Issues issues;
        std::string error;
        EXPECT_TRUE(fp_v2::FloorplanChecker::check(root, "proj", "top", qdc, layout, issues, error));
        EXPECT_EQ(error, "");
        return issues;
    }
};

}  // namespace

TEST(FloorPlanningLayout, OptionsSitsInTheRtlTreeWithOnlyTheAtomListAction)
{
    fp_v2::FloorPlanningWidget panel(QStringLiteral("layout-test"));
    prepare(panel, 1366);

    const auto buttons = panel.findChildren<QToolButton*>("floorplanOptions");
    ASSERT_EQ(buttons.size(), 1);
    QToolButton* options = buttons.front();

    QWidget* owner = options->parentWidget();
    while (owner && !qobject_cast<fp_v2::SynthResourceHierarchyWidget*>(owner)) {
        owner = owner->parentWidget();
    }
    EXPECT_NE(owner, nullptr) << "Options belongs to the RTL hierarchy tree";

    auto* toolBar = panel.findChild<QToolBar*>();
    ASSERT_NE(toolBar, nullptr);
    for (QAction* action : toolBar->actions()) {
        EXPECT_NE(action->text(), "Options") << "Options left the panel toolbar";
    }

    EXPECT_EQ(options->popupMode(), QToolButton::InstantPopup);
    ASSERT_NE(options->menu(), nullptr);
    const QList<QAction*> actions = options->menu()->actions();
    ASSERT_EQ(actions.size(), 1);
    EXPECT_EQ(actions.front()->text(), "Show Atom List and Primitive columns");
    EXPECT_TRUE(actions.front()->isCheckable());
}

TEST(FloorplanIssues, TheCheckerRefusesAMergedAtomFromTheOwnerTable)
{
    CheckerProject project;
    project.writeTable(R"({"schema_version": 2, "netlist_sha256": "a", "top": "top",
        "instances": [{"path": ["u_a"], "module": "m"}, {"path": ["u_b"], "module": "m"}],
        "atoms": [{"name": "bram0", "type": "TDP36K", "owners": [["u_a"], ["u_b"]]}]})");
    std::ofstream(project.qdc) << "set_region u_a clb(2,2):clb(4,4) p1\n"
                                  "set_region u_b clb(6,6):clb(8,8) p2\n";

    EXPECT_TRUE(mentions(project.check().errors,
                         "Atom 'bram0' holds logic of instances placed in partitions 'p1', 'p2'"));
}

TEST(FloorplanIssues, TheCheckerReadsThePortsFromThePostSynthesisBlif)
{
    CheckerProject project;
    std::ofstream(project.root / "proj_post_synth.blif")
        << ".model top\n.inputs clk \\\n enable\n.outputs dout\n.end\n"
           ".model sub\n.inputs other\n.end\n";
    std::ofstream(project.qdc) << "set_region enable clb(2,2):clb(4,4) p1\n"
                                  "set_region other clb(6,6):clb(8,8) p2\n";

    const fp_v2::DeviceGrid::Issues issues = project.check();
    EXPECT_TRUE(mentions(issues.errors, "'p1' names pads: 'enable'"));
    EXPECT_FALSE(mentions(issues.errors, "'p2' names pads")) << "only the top model's ports";
}

TEST(FloorplanIssues, WithoutAnOwnerTableTheCheckIsAnErrorNotNoIssues)
{
    CheckerProject project;
    std::filesystem::remove(fp_v2::floorplanningArtifact(project.root, "proj", "atomsets.json"));
    fp_v2::DeviceGrid::Issues issues;
    std::string error;
    EXPECT_FALSE(fp_v2::FloorplanChecker::check(project.root, "proj", "top", project.qdc,
                                             project.layout, issues, error));
    EXPECT_NE(error.find("owner table"), std::string::npos) << error;
}

TEST(FloorplanIssues, AParentPaysOnlyForWhatNoConstrainedChildTakesAndClbIsAnEstimate)
{
    // core owns 20 luts itself; core.big owns 60 more. core.big has its own partition, so
    // p_core needs 2 clb tiles, not 6 -- and a clb shortfall is a warning (D4), a dsp one an
    // error.
    CheckerProject project;
    std::string atoms;
    for (int i = 0; i < 80; ++i) {
        atoms += std::string(atoms.empty() ? "" : ",") + R"({"name": "a)" + std::to_string(i) +
                 R"(", "type": "$lut", "owners": [)" +
                 (i < 20 ? R"(["core"])" : R"(["core", "big"])") + R"(], "rule": "recorded"})";
    }
    atoms += R"(,{"name": "m", "type": "QL_DSP4_MULT", "owners": [["core", "big"]], "rule": "recorded"})";
    project.writeTable(R"({"schema_version": 2, "netlist_sha256": "a", "top": "top",
        "instances": [{"path": ["core"]}, {"path": ["core", "big"]}], "atoms": [)" + atoms + "]}");
    std::ofstream(project.qdc) << "set_region core clb(2,2):clb(3,2) p_core\n"
                               << "set_region core.big clb(2,5):clb(3,5) p_big\n";

    const fp_v2::DeviceGrid::Issues issues = project.check();
    auto mentions = [](const auto& bucket, const std::string& text) {
        return std::any_of(bucket.begin(), bucket.end(),
                           [&](const auto& issue) { return issue.first.find(text) != std::string::npos; });
    };
    EXPECT_FALSE(mentions(issues.errors, "'p_core' needs")) << "p_core holds 2 tiles' worth";
    EXPECT_FALSE(mentions(issues.warnings, "'p_core' needs"));
    EXPECT_TRUE(mentions(issues.warnings, "'p_big' needs 5 clb tiles")) << "clb is a warning";
    EXPECT_TRUE(mentions(issues.errors, "'p_big' needs 1 dsp tiles")) << "dsp is an error";
}

TEST(FloorplanIssues, AWrapperAndItsOnlyChildGiveTheAtomsToTheChild)
{
    // u_wrap holds nothing but u_core, so both list the same atoms. The deeper path takes them,
    // as the constraint writer does: p_core is sized for them and p_wrap is left with none,
    // which the writer skips with a warning.
    CheckerProject project;
    std::string atoms;
    for (int i = 0; i < 40; ++i) {
        atoms += std::string(atoms.empty() ? "" : ",") + R"({"name": "a)" + std::to_string(i) +
                 R"(", "type": "$lut", "owners": [["u_wrap", "u_core"]], "rule": "recorded"})";
    }
    project.writeTable(R"({"schema_version": 2, "netlist_sha256": "a", "top": "top",
        "instances": [{"path": ["u_wrap"]}, {"path": ["u_wrap", "u_core"]}], "atoms": [)" +
                       atoms + "]}");
    std::ofstream(project.qdc) << "set_region u_wrap clb(2,2):clb(3,9) p_wrap\n"
                               << "set_region u_wrap.u_core clb(2,5):clb(2,5) p_core\n";

    const fp_v2::DeviceGrid::Issues issues = project.check();
    auto mentions = [](const auto& bucket, const std::string& text) {
        return std::any_of(bucket.begin(), bucket.end(),
                           [&](const auto& issue) { return issue.first.find(text) != std::string::npos; });
    };
    EXPECT_TRUE(mentions(issues.warnings, "'p_core' needs 3 clb tiles"));
    EXPECT_TRUE(mentions(issues.warnings, "'p_wrap' is left with no atom"));
    EXPECT_FALSE(mentions(issues.errors, "'p_wrap'"));
    EXPECT_FALSE(mentions(issues.warnings, "'p_wrap' needs"));
}

TEST(FloorplanIssues, TheWholeDesignIsShallowerThanAnyInstanceWhateverItsNameLength)
{
    // The top's name is longer than u_alu's path, but it is the whole design: u_alu's atoms go
    // to p_alu and p_all keeps only the rest, as the constraint writer assigns them.
    CheckerProject project;
    std::string atoms;
    for (int i = 0; i < 40; ++i) {
        atoms += std::string(atoms.empty() ? "" : ",") + R"({"name": "a)" + std::to_string(i) +
                 R"(", "type": "$lut", "owners": [)" + (i < 4 ? "[]" : R"(["u_alu"])") +
                 R"(], "rule": "recorded"})";
    }
    project.writeTable(R"({"schema_version": 2, "netlist_sha256": "a",
        "top": "fpga_top_wrapper", "instances": [{"path": ["u_alu"]}], "atoms": [)" + atoms +
                       "]}");
    std::ofstream(project.qdc) << "set_region fpga_top_wrapper clb(2,2):clb(2,2) p_all\n"
                               << "set_region u_alu clb(2,5):clb(2,5) p_alu\n";

    const fp_v2::DeviceGrid::Issues issues = project.check();
    auto mentions = [](const auto& bucket, const std::string& text) {
        return std::any_of(bucket.begin(), bucket.end(),
                           [&](const auto& issue) { return issue.first.find(text) != std::string::npos; });
    };
    EXPECT_FALSE(mentions(issues.warnings, "'p_alu' is left with no atom"));
    EXPECT_TRUE(mentions(issues.warnings, "'p_alu' needs 3 clb tiles"));
    EXPECT_FALSE(mentions(issues.warnings, "'p_all' needs")) << "p_all holds 4 atoms, one tile";
}

TEST(RtlInstanceModel, WrongTypedVerdictFieldsGiveAMessageNotAnException)
{
    const auto verdicts = writeQdc("fp_rtl_types_verdicts", R"({"instances": {
        "core": {"verdict": 3, "atom_count": "many", "warnings": [7, "real warning"]},
        "core.a": {"verdict": "complete", "atom_count": 4}}})");

    fp_v2::RtlInstanceModel model;
    model.load(loadTable("fp_rtl_types_table", R"({"schema_version": 2, "netlist_sha256": "a",
        "top": "top", "instances": [{"path": ["core"]}, {"path": ["core", "a"]}], "atoms": []})"));
    bool merged = true;
    EXPECT_NO_THROW(merged = model.mergeVerdicts(verdicts));
    EXPECT_FALSE(merged);
    EXPECT_NE(model.error().find("\"verdict\" of 'core'"), std::string::npos) << model.error();

    const auto byPath = [&](const std::string& path) {
        return *std::find_if(model.instances().begin(), model.instances().end(),
                             [&](const fp_v2::RtlInstance& i) { return i.path == path; });
    };
    EXPECT_EQ(byPath("core").status, "unknown");
    EXPECT_EQ(byPath("core").statusReason, "real warning");
    EXPECT_EQ(byPath("core.a").status, "complete") << "the well-typed entries still merge";
}

TEST(OwnerTable, WrongTypedEntriesAreSkippedNotAnException)
{
    const auto path = writeTempJson(std::filesystem::temp_directory_path() / "fp_owner_types",
                                    "atomsets.json", R"({"schema_version": 2, "netlist_sha256": "a",
        "top": "top", "instances": [{"path": 5}, {"path": ["core"]}],
        "atoms": [{"name": 7}, {"name": "x", "type": "$lut", "owners": "core"},
                  {"name": "y", "type": "$lut", "owners": [["core"]]},
                  {"name": "z", "type": 3, "owners": [["core"]]}]})");
    fp_v2::OwnerTable table;
    std::string error;
    bool loaded = false;
    EXPECT_NO_THROW(loaded = fp_v2::loadOwnerTable(path, table, error));
    ASSERT_TRUE(loaded) << error;
    EXPECT_EQ(table.instances, (std::vector<std::string>{"core"}));
    EXPECT_EQ(table.atomNames.at("core"), (std::vector<std::string>{"y", "z"}));
    EXPECT_EQ(table.atomTypes.at("z"), "") << "a type that is not a string is unknown";
}

TEST(PointAnimation, WithoutAnimationsTheSameTargetMovesTheViewAgain)
{
    const QVariant before = qApp->property("disableAnimations");
    qApp->setProperty("disableAnimations", true);
    fp_v2::PointAnimation animation(nullptr);
    QSignalSpy moved(&animation, &fp_v2::PointAnimation::pointChanged);
    animation.start(QPointF(0, 0), QPointF(5, 5));
    animation.start(QPointF(9, 9), QPointF(5, 5));
    qApp->setProperty("disableAnimations", before);
    ASSERT_EQ(moved.count(), 2);
    EXPECT_EQ(moved.at(1).at(0).toPointF(), QPointF(5, 5));
}

namespace {

// The Name cell of `name` in the partitions table, or null.
QTableWidgetItem* partitionNameCell(QTableWidget* table, const QString& name)
{
    const QList<QTableWidgetItem*> hits = table->findItems(name, Qt::MatchExactly);
    return hits.isEmpty() ? nullptr : hits.first();
}

// Renames as an edit in the table does, and returns the warning it showed, if any.
QString renamePartition(QTableWidget* table, const QString& from, const QString& to)
{
    QString warning;
    QTimer::singleShot(0, [&warning]() {
        if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
            warning = box->text();
            box->close();
        }
    });
    QTableWidgetItem* cell = partitionNameCell(table, from);
    EXPECT_NE(cell, nullptr) << "no partition " << from.toStdString();
    if (cell) cell->setText(to);
    qApp->processEvents();
    return warning;
}

}  // namespace

TEST(FloorplanPartitionName, AnEmptyOrBlankNameIsRefused)
{
    fp_v2::FloorPlanningWidget panel(QStringLiteral("name-test"));
    prepare(panel, 1366);
    panel.findChild<fp_v2::DeviceGridWidget*>()->createNewPartition("p1");
    auto* list = panel.findChild<fp_v2::PartitionsListWidget*>();
    auto* table = list->findChild<QTableWidget*>();
    QSignalSpy renamed(list, &fp_v2::PartitionsListWidget::partitionRenamed);

    for (const QString& blank : {QString{}, QString("   ")}) {
        EXPECT_EQ(renamePartition(table, "p1", blank), "");
        EXPECT_NE(partitionNameCell(table, "p1"), nullptr)
            << "'" << blank.toStdString() << "' replaced the name";
    }
    EXPECT_EQ(renamed.count(), 0);
}

TEST(FloorplanPartitionName, TheHeadingShowsTheNewName)
{
    fp_v2::FloorPlanningWidget panel(QStringLiteral("name-test"));
    prepare(panel, 1366);
    panel.findChild<fp_v2::DeviceGridWidget*>()->createNewPartition("p1");
    auto* table = panel.findChild<fp_v2::PartitionsListWidget*>()->findChild<QTableWidget*>();
    auto* heading = panel.findChild<QLabel*>("fpPartitionRtlHeading");
    ASSERT_NE(heading, nullptr);
    ASSERT_TRUE(heading->text().contains("p1")) << heading->text().toStdString();

    EXPECT_EQ(renamePartition(table, "p1", "p_core"), "");
    EXPECT_TRUE(heading->text().contains("p_core")) << heading->text().toStdString();
    EXPECT_FALSE(heading->text().contains("p1")) << heading->text().toStdString();
}

// The names in use follow each rename: the new name is taken, the old one is free.
TEST(FloorplanPartitionName, ARenameTakesTheNewNameAndFreesTheOldOne)
{
    fp_v2::FloorPlanningWidget panel(QStringLiteral("name-test"));
    prepare(panel, 1366);
    auto* grid = panel.findChild<fp_v2::DeviceGridWidget*>();
    grid->createNewPartition("p1");
    grid->createNewPartition("p2");
    auto* table = panel.findChild<fp_v2::PartitionsListWidget*>()->findChild<QTableWidget*>();

    EXPECT_TRUE(renamePartition(table, "p2", "p1").contains("already in use"));
    EXPECT_NE(partitionNameCell(table, "p2"), nullptr);

    EXPECT_EQ(renamePartition(table, "p1", "p_a"), "");
    EXPECT_TRUE(renamePartition(table, "p2", "p_a").contains("already in use"))
        << "a second partition took the renamed one's new name";
    EXPECT_NE(partitionNameCell(table, "p2"), nullptr);

    EXPECT_EQ(renamePartition(table, "p2", "p1"), "") << "the old name is free again";
    EXPECT_NE(partitionNameCell(table, "p_a"), nullptr);
    EXPECT_NE(partitionNameCell(table, "p1"), nullptr);
    EXPECT_EQ(partitionNameCell(table, "p2"), nullptr);
}
