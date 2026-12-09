#pragma once

#include <string>
#include <vector>
#include <set>
#include <map>

#include <QDebug>
#include <QString>

namespace fp_v2 {

// Classifies an atom by the hard-block primitive embedded in its name (see
// dspv2_sim.v / QL_DSP4_leaves.v / brams_final_map.v in the device data): every DSP
// primitive is named "QL_DSP*" (QL_DSPV2, and the QL_DSP4_* leaves), and every BRAM macro
// techmaps down to a type isBramCellType() accepts. Anything else (luts, adder_carry,
// sdffre, ...) packs into ordinary CLB fabric.
//
// [aurora2#2377] realType, when known, is checked instead of atomName: a hard macro
// instance (a BRAM, say) keeps its original RTL instance name through synthesis rather
// than getting a name Yosys derives from its type, so the name-substring check below
// silently misclassifies it as CLB. realType is the atom's actual Yosys cell type, from the
// owner table (OwnerTable::atomTypes), and is never wrong the way a name guess can be; pass
// "" when it is unknown and the name-substring guess runs instead.
//
// Shared between the Atom List column (SynthResourceHierarchyWidget) and Partition's
// running clb/dsp/bram counts, so the two can never disagree on what an atom is.
// The BRAM cell types the ql-qlf yosys plugin emits: TDP36K, SDP36K, TDP_ECC36K or
// SDP_ECC36K, alone or followed by "_BRAM_..." or "_FIFO_..." (ql_*bram*_types.cc).
inline bool isBramCellType(const std::string& type) {
    if ((type.rfind("TDP", 0) != 0) && (type.rfind("SDP", 0) != 0)) return false;
    std::size_t at = 3;
    if (type.compare(at, 4, "_ECC") == 0) at += 4;
    if (type.compare(at, 3, "36K") != 0) return false;
    at += 3;
    return (at == type.size()) || (type[at] == '_');
}

inline QString classifyAtomType(const std::string& atomName, const std::string& realType = "") {
    const std::string& probe = !realType.empty() ? realType : atomName;
    if (probe.find("QL_DSP") != std::string::npos) return "dsp";
    if (!realType.empty()) return isBramCellType(realType) ? "bram" : "clb";
    if (atomName.find("DP_ECC36K") != std::string::npos) return "bram";
    return "clb";
}

// A DSP-V4 tile holds many QL_DSP4_* leaf cells but exactly one QL_DSP4_MULT
// (dsp4_logical_map.v), so only that leaf counts as a tile. Its leaves share one owner, so
// an RTL selection holds the multiplier with them; an atom picked on its own may not.
// Without the real type every DSP atom counts as one.
inline bool countsAsDspTile(const std::string& realType) {
    return realType.rfind("QL_DSP4_", 0) != 0 || realType == "QL_DSP4_MULT";
}

// [aurora2#1725 stage P7] One instance's row from design_resources.json.
//
// Only ever consulted for instances that have NO atoms of their own -- see
// Partition::addElement(). Once synthesis has run, atomsets.json gives the real atoms and
// those are counted directly; this exists for the window before that, where the atom-based
// path has nothing at all to count and a user is nonetheless drawing regions.
// design_resources.json also carries lut/ff/carry, which are not read here: the panel's own
// atom-based tally already covers those post-synthesis.
struct DesignResourceEntry {
    int clbEst = 0;      // already in TILES, the unit DeviceGrid::requiredResources() reports
    int dsp = 0;
    int bram = 0;

    // [aurora2#1725 stage P7] Tier 2 only: CLB tiles the placer actually used for this
    // instance. Absent at tier 1, before packing, where CLBs do not exist yet -- hence the explicit
    // flag rather than a sentinel, so "not measured" cannot be read as "measured zero".
    int clbActual = 0;
    bool hasClbActual = false;
    // The instance shares at least one cluster with an instance outside its own subtree, so
    // clbActual counts tiles it does not solely own and summing such rows over-counts.
    bool clbActualShared = false;
};

// [aurora2#1725 stage P7] design_resources.json as a whole. `tier` is not decoration: both
// tiers share a shape, so it is the only thing distinguishing tier 1's packing-density
// estimate of CLB tiles from tier 2's measured placement, and A.13.5 requires it be
// surfaced rather than silently absorbed. Both tiers are post-synthesis -- there is no
// tier derived from the RTL, so no figure here is ever a pre-synthesis guess.
struct DesignResources {
    int tier = 0;                 // 0 = no file loaded, else 1 (synthesis) or 2 (placement)
    std::string tierName;
    std::map<std::string, DesignResourceEntry> instances;
    bool valid() const { return tier > 0; }
};

// [aurora2#1725 stage P4] One instance's grade from validation.json, as the FloorPlanning
// trees render it: greyed out when synthesis deleted it, flagged when its atom set is only
// partially trustworthy. Lives here rather than on a widget because both the netlist tree and
// the partition tree take it, and FloorPlanningWidget only forward-declares those.
struct InstanceVerdict {
    std::string verdict;   // "complete" | "partial" | "deleted" | "unknown"
    std::string reason;    // why it was deleted, or which check failed
    std::vector<std::string> notes;  // e.g. cells placed by their scopename, not their name
};

// [aurora2#1725 stage P7] Where one constrained instance's atoms actually ended up, from
// <project>_floorplanning_placement.json -- the only artifact that measures placement rather
// than stating intent. Drives the status icon on an RTL row: all atoms inside its region is a
// pass, any atom outside is a partial placement, and the atoms below say which ones and where,
// because "partially placed" on its own gives the user nothing to act on.
struct PlacedAtom {
    std::string name;
    int x = -1;
    int y = -1;
    // False when the atom's cluster appears in no .place row at all -- unplaced, not misplaced.
    bool located = false;
};

struct InstancePlacement {
    std::string partition;   // the partition that constrains this instance
    std::string region;      // human description, e.g. "region x[2..14] y[68..79]"
    int atomsTotal = 0;
    int inRegion = 0;
    std::vector<PlacedAtom> outside;

    // Measured and clean. atomsTotal == 0 means the instance contributed no atoms to the
    // placement at all, which is not the same as "every atom is where it should be".
    bool fullyPlaced() const { return atomsTotal > 0 && inRegion == atomsTotal; }
    bool partiallyPlaced() const { return atomsTotal > 0 && inRegion != atomsTotal; }
};

class HierarhyElement {
public:
    HierarhyElement(const std::string& path): path(path) {}
    HierarhyElement(const std::string& path, bool isLeaf): path(path), isLeaf(isLeaf) {}
    HierarhyElement(const std::string& path, bool isLeaf, std::set<std::string> vprNames)
        : path(path), isLeaf(isLeaf), vprNames(std::move(vprNames)) {}

    // Identity is the RTL path, and only the path -- which is what operator< already
    // orders by, so a set holding this can never contain two elements that compare equal
    // here. Comparing isLeaf as well made the two disagree: a .qdc round trip returns the
    // same constraint with isLeaf defaulted (the file states RTL names, not tree shape),
    // and an element-wise == then reported the partition as changed when nothing had.
    bool operator==(const HierarhyElement& rhs) const {
        return path == rhs.path;
    }

    std::string path;          // user RTL name
    bool isLeaf = true;
    std::set<std::string> vprNames;  // resolved VPR atom names

    bool operator<(const HierarhyElement& rhs) const { return path < rhs.path; }
};

class HierarhyElements {
public:
    bool empty() const { return m_elements.empty(); }
    bool operator==(const HierarhyElements& rhs) const {
        if (size() != rhs.size()) {
            return false;
        }
        return m_elements == rhs.m_elements;
    }

    const std::set<HierarhyElement>& data() const { return m_elements; }

    std::size_t size() const { return m_elements.size(); }

    void clear() { m_elements.clear(); }

    bool contains(const std::string& path) const {
        return m_elements.find(HierarhyElement{path}) != m_elements.end();
    }

    std::set<HierarhyElement>::const_iterator begin() const { return m_elements.begin(); }
    std::set<HierarhyElement>::const_iterator end()   const { return m_elements.end(); }

    void insert(const std::set<HierarhyElement>& elements) {
        m_elements.insert(elements.begin(), elements.end());
    }
    void insert(const HierarhyElement& element) {
        m_elements.insert(element);
    }

private:
    std::set<HierarhyElement> m_elements;
};

}  // namespace fp_v2
