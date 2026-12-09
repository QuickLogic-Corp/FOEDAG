#include "QdcSerializer.h"

#include "AtomSets.h"
#include "DeviceGrid.h"
#include "HierarhyElement.h"
#include "Utils/FileUtils.h"
#include "Utils/StringUtils.h"

#include <QDebug>

#include <algorithm>
#include <cctype>
#include <fstream>

#include <map>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <utility>
#include <vector>

namespace fp_v2 {

namespace {

bool isBlank(char c) { return c == ' ' || c == '\t' || c == '\r'; }

std::string unquote(const std::string& word)
{
    if (word.size() >= 2 && word.front() == '"' && word.back() == '"') {
        return word.substr(1, word.size() - 2);
    }
    return word;
}

// A name with a blank, comma or '#' would otherwise read back as several words, a list or a
// comment.
std::string quoteIfNeeded(const std::string& name)
{
    return (name.find_first_of(" \t,#") == std::string::npos) ? name : '"' + name + '"';
}

// Splits on commas outside quotes and parentheses.
std::vector<std::string> splitList(const std::string& word)
{
    std::vector<std::string> items;
    std::string current;
    bool quoted = false;
    int depth = 0;
    auto flush = [&]() {
        if (!current.empty()) {
            items.push_back(unquote(current));
        }
        current.clear();
    };
    for (char c : word) {
        if (c == '"') {
            quoted = !quoted;
        } else if (!quoted && c == '(') {
            ++depth;
        } else if (!quoted && c == ')') {
            --depth;
        } else if (!quoted && depth == 0 && c == ',') {
            flush();
            continue;
        }
        current += c;
    }
    flush();
    return items;
}

constexpr std::string_view kUtf8Bom = "\xEF\xBB\xBF";

void dropUtf8Bom(std::string& line)
{
    if (line.compare(0, kUtf8Bom.size(), kUtf8Bom) == 0) line.erase(0, kUtf8Bom.size());
}

}  // namespace

std::optional<SetRegionCommand> QdcSerializer::parseSetRegion(const std::string& line)
{
    SetRegionCommand command;
    std::vector<std::string> words;
    std::string current;
    bool quoted = false;
    int depth = 0;
    bool gap = false;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (!quoted && c == '#') {
            command.comment = line.substr(i);
            FOEDAG::StringUtils::trim(command.comment);
            break;
        }
        if (!quoted && isBlank(c)) {
            gap = true;
            continue;
        }
        if (gap && depth == 0 && !current.empty() && current.back() != ',' && c != ',') {
            words.push_back(current);
            current.clear();
        }
        gap = false;
        if (c == '"') {
            quoted = !quoted;
        } else if (!quoted && c == '(') {
            ++depth;
        } else if (!quoted && c == ')') {
            --depth;
        }
        current += c;
    }
    if (!current.empty()) {
        words.push_back(current);
    }

    if (quoted || depth != 0 || words.size() < 3 || words.size() > 4 || words[0] != "set_region") {
        return std::nullopt;
    }
    command.elements = splitList(words[1]);
    command.regions = splitList(words[2]);
    if (words.size() == 4) {
        command.partitionName = unquote(words[3]);
    }
    if (command.elements.empty() || command.regions.empty()) {
        return std::nullopt;
    }
    return command;
}

bool QdcSerializer::save(const DeviceGrid& device, const std::filesystem::path& overrideFilePath)
{
    const std::filesystem::path filePath = overrideFilePath.empty() ? m_path : overrideFilePath;
    // Any spelling of the version line is replaced by the one this panel writes.
    std::string content{kVersionHeader};
    content += "\n";
    std::istringstream reserved(m_reservedContent);
    for (std::string line; std::getline(reserved, line);) {
        if (!isVersion2Line(line)) content += line + "\n";
    }
    content += serialize(device);
    return FOEDAG::FileUtils::WriteToFile(filePath, content);
}

std::string QdcSerializer::serialize(const DeviceGrid& device)
{
    std::string content;
    for (const auto& [id, partition]: device.partitions()) {
        if (partition->elements().empty()) {
            continue;
        }

        // [aurora2#1725 stage P1] RTL names only -- never element.vprNames, and never a
        // pattern derived from the tree's shape. Writing resolved VPR atom names is what
        // produced the defect this feature fixes: an enumerated .qdc can never be complete,
        // and those names are in a different namespace from the atoms VPR places (A.P3).
        //
        // A whole-instance selection is written as the plain RTL path -- "dut.instPerm20009",
        // not "dut.instPerm20009.*". REQ-003 reserves that ".*" wildcard for
        // _constraints.xml generation; GenerateIOFloorPlanConstraints() appends it itself for
        // the tokens it recognises as instances, so writing it here loses nothing.
        std::string elementsStr = "";
        int elementsCounter = 0;
        for (const HierarhyElement& element: partition->elements()) {
            elementsStr += quoteIfNeeded(element.path);
            elementsCounter++;
            if (elementsCounter < partition->elements().size()) {
                elementsStr += ",";
                elementsStr += lfCommandDelimiter();
            }
        }

        // collect regions
        std::string regionsStr;
        int regionCounter = 0;
        for (const auto& [id, region]: partition->regions()) {
            const TilePtr& blTile = device.tile(region->bottomLeftTileIndex());
            const TilePtr& trTile = device.tile(region->topRightTileIndex());

            const bool isBottomLeftTileFullyIncluded = region->contains(blTile->index());
            const bool isTopRightTileFullyIncluded = region->contains(trTile->index());

            std::string bottomLeftStr;
            if (isBottomLeftTileFullyIncluded) {
                bottomLeftStr = blTile->name().toStdString();
            } else {
                bottomLeftStr = device.buildTileSymbolicName(Tile::Type::Clb, region->bottomLeftTileIndex());
            }

            std::string topRightStr;
            if (isTopRightTileFullyIncluded) {
                topRightStr = trTile->name().toStdString();
            } else {
                topRightStr = device.buildTileSymbolicName(Tile::Type::Clb, region->topRightTileIndex());
            }

            std::string regionStr{bottomLeftStr};
            if (topRightStr != bottomLeftStr) {
                regionStr += ":";
                regionStr += topRightStr;
            }

            regionsStr += regionStr;

            regionCounter++;
            if (regionCounter < partition->regions().size()) {
                regionsStr += ",";
                regionsStr += lfCommandDelimiter();
            }
        }

        // aggregate line
        std::string line = "set_region ";
        line += lfCommandDelimiter();

        line += elementsStr;

        line += " ";
        line += lfCommandDelimiter();

        line += regionsStr;

        line += " ";
        line += lfCommandDelimiter();

        line += quoteIfNeeded(partition->name());

        if (!partition->comment().empty()) {
            line += "  ";
            line += partition->comment();
        }

        line += "\n\n";

        // add line to context
        content += line;
    }

    return content;
}

void QdcSerializer::load(DeviceGrid& device, const std::filesystem::path& overrideFilePath)
{
    const std::filesystem::path filePath = overrideFilePath.empty() ? m_path : overrideFilePath;
    std::vector<std::string> lines = readCommands(filePath);
    if (!lines.empty()) {
        load(device, lines);
    }
}

void QdcSerializer::load(DeviceGrid& device, const std::vector<std::string>& lines)
{
    m_reservedContent.clear();
    device.clearPartitions();
    device.context()->resetIds();

    // A partition named on several lines is one partition with the union of their elements
    // and regions; two partitions with one name would collide in _constraints.xml.
    std::map<std::string, PartitionPtr> partitionsByName;

    for (const std::string& line: lines) {
        if (FOEDAG::StringUtils::startsWith(line, "set_region")) {
            const std::optional<SetRegionCommand> command = parseSetRegion(line);

            // [aurora2#1725] Parse every region BEFORE anything reaches the device. The
            // partition used to be added first and each region restored as it parsed, so one
            // bad coordinate left a partition holding elements and no region; serialize()
            // skips only partitions with no ELEMENTS, so the next save rewrote it without the
            // region and a typo in a hand-edited .qdc silently destroyed the constraint it
            // was in.
            //
            // A line we cannot fully parse is kept in m_reservedContent instead, which save()
            // writes back, so the file survives the round trip untouched and the user can fix
            // the typo by hand. The partition is not created: a half-loaded one is exactly
            // what caused the loss.
            std::vector<std::pair<Tile::Index, Tile::Index>> parsedRegions;
            bool regionsOk = true;

            if (command) {
                for (const std::string& regionStr: command->regions) {
                    std::vector<std::string> regionTokens = FOEDAG::StringUtils::tokenize(regionStr, ":");
                    std::optional<TileDescriptor> bottomLeftOpt;
                    std::optional<TileDescriptor> topRightOpt;

                    if (regionTokens.size() == 1) {
                        // special case: a single tile is its own bottom-left and top-right
                        bottomLeftOpt = extractGridCoord(regionTokens[0]);
                        topRightOpt = bottomLeftOpt;
                        if (!bottomLeftOpt) {
                            qCritical() << "syntax error for regions" << QString::fromStdString(regionStr) << "coudn't extract start and end points";
                        }
                    } else if (regionTokens.size() == 2) {
                        bottomLeftOpt = extractGridCoord(regionTokens[0]);
                        topRightOpt = extractGridCoord(regionTokens[1]);
                        if (!bottomLeftOpt || !topRightOpt) {
                            qCritical() << "syntax error for regions" << QString::fromStdString(regionStr) << "coudn't extract bottomLeft or topRight indexes";
                        }
                    } else {
                        qCritical() << "syntax error for regions" << QString::fromStdString(regionStr);
                    }

                    if (!bottomLeftOpt || !topRightOpt) {
                        regionsOk = false;
                        break;
                    }
                    parsedRegions.emplace_back(device.toBottomLeftGridIndex(bottomLeftOpt.value()),
                                               device.toTopRightGridIndex(topRightOpt.value()));
                }
            } else {
                regionsOk = false;
            }

            if (!regionsOk) {
                qCritical() << "keeping the unparsable line as-is so saving cannot discard it:"
                            << QString::fromStdString(line);
                m_reservedContent += line + "\n";
                continue;
            }

            const std::string& partitionName = command->partitionName;
            PartitionPtr partition;
            if (const auto named = partitionsByName.find(partitionName);
                !partitionName.empty() && named != partitionsByName.end()) {
                partition = named->second;
                if (!command->comment.empty()) {
                    partition->setComment(partition->comment().empty()
                                              ? command->comment
                                              : partition->comment() + " " + command->comment);
                }
            } else {
                partition = std::make_shared<Partition>(device.context(), partitionName);
                partition->setComment(command->comment);
                device.addPartition(partition);
                if (!partitionName.empty()) {
                    partitionsByName[partitionName] = partition;
                }
            }

            // A ".*" suffix is still accepted: serialize() wrote one for every non-leaf
            // element until stage P1, and the testcase .qdc files are hand-written in that
            // form. It is stripped rather than kept, so the path stored here is the RTL name
            // in both cases and a load/save round trip normalises the older form to it.
            //
            // isLeaf is a note about the tree, not about the file, and a bare path cannot say
            // which it was -- so it never decides anything outside the panel, which recomputes
            // it from the rows it actually has (see fillPartitionWithSelectedElements()).
            for (std::string path: command->elements) {
                const bool subtree = FOEDAG::StringUtils::endsWith(path, ".*");
                if (isElementPattern(subtree ? path.substr(0, path.size() - 2) : path)) {
                    // A pattern stays as written: without its ".*" the flow would match
                    // only atoms named exactly like it.
                    partition->addElement(HierarhyElement{path, false});
                } else if (subtree) {
                    FOEDAG::StringUtils::removeSuffix(path, ".*");
                    partition->addElement(HierarhyElement{path, false});
                } else {
                    partition->addElement(HierarhyElement{path, true});
                }
            }

            for (const auto& [bottomLeftIndex, topRightIndex]: parsedRegions) {
                device.restoreRegion(partition, bottomLeftIndex, topRightIndex);
            }
        } else {
            m_reservedContent += line + "\n";
        }
    }
}

bool QdcSerializer::isVersion2Line(const std::string& line)
{
    static const std::regex pattern(R"(^\s*#\s*version\s+2(\.0)?\s*$)", std::regex::icase);
    return std::regex_match(line, pattern);
}

bool QdcSerializer::isSetRegionCommand(const std::string& command)
{
    std::istringstream words(command);
    std::string first;
    words >> first;
    return first == "set_region";
}

bool QdcSerializer::isVersion2(const std::filesystem::path& filePath)
{
    std::ifstream stream(filePath);
    std::string line;
    for (bool first = true; std::getline(stream, line); first = false) {
        if (first) dropUtf8Bom(line);
        std::string text = line;
        FOEDAG::StringUtils::trim(text);
        if (!text.empty()) return isVersion2Line(text);
    }
    return false;
}

std::optional<std::string> QdcSerializer::versionLineOfALegacyFile(const std::filesystem::path& filePath)
{
    if (isVersion2(filePath)) return std::nullopt;
    std::ifstream stream(filePath);
    std::string line;
    for (int number = 1; std::getline(stream, line); ++number) {
        std::string text = line;
        FOEDAG::StringUtils::trim(text);
        if (number == 1) dropUtf8Bom(text);
        if (text.empty() || text[0] != '#') continue;
        std::string rest = text.substr(1);
        FOEDAG::StringUtils::trim(rest);
        std::transform(rest.begin(), rest.end(), rest.begin(),
                       [](unsigned char c) { return std::tolower(c); });
        if (!FOEDAG::StringUtils::startsWith(rest, "version")) continue;
        if (rest.size() > 7 && std::isalnum(static_cast<unsigned char>(rest[7]))) continue;
        return "line " + std::to_string(number) + ": " + text;
    }
    return std::nullopt;
}

std::vector<std::string> QdcSerializer::readCommands(const std::filesystem::path& filePath)
{
    std::vector<std::string> commands;
    std::string content = FOEDAG::FileUtils::GetFileContent(filePath);

    // Fixes CRLF -> LF, valid case for WIN32 platform
    FOEDAG::StringUtils::replaceAllInPlace(content, "\r", "");

    // remove all command delimiters, 1 line = 1 whole command
    FOEDAG::StringUtils::replaceAllInPlace(content, lfCommandDelimiter(), "");

    FOEDAG::StringUtils::replaceAllInPlace(content, "\n\n", "\n");

    std::vector<std::string> lines = FOEDAG::StringUtils::tokenize(content, "\n");
    for (std::string line: lines) {
      line = FOEDAG::StringUtils::trim(line);

      if (line.empty()){
        continue; // Skip empty line
      }

      // [aurora2#1725] Comments are user content and are returned intact -- whole-line ones
      // for load() to keep in m_reservedContent, trailing ones for it to carry on the
      // partition they annotate. They used to be stripped here and dropped, and since
      // m_reservedContent is filled only from the lines load() receives, every comment in
      // the .qdc was destroyed by the next save. The testcase .qdc files carry their entire
      // rationale in such headers.
      //
      // Consumers therefore have to expect them: see GenerateIOFloorPlanConstraints(),
      // which would otherwise read a comment's first word as a command name.
      commands.push_back(line);
    }

    return commands;
}

std::optional<TileDescriptor> QdcSerializer::extractGridCoord(const std::string& data)
{
    static auto extractGridCoord = [](const std::string& idxStr, Tile::Type type)->std::optional<TileDescriptor> {
        std::vector<std::string> tokens = FOEDAG::StringUtils::tokenize(idxStr, ",");
        if (tokens.size() == 2) {
            // [aurora2#1725] The .qdc is user-editable, so these tokens are untrusted:
            // "clb(abc,2)" makes std::stoi throw invalid_argument and a large value makes it
            // throw out_of_range. Nothing anywhere in the load path catches -- not
            // QdcSerializer, not DeviceGrid, not FloorPlanningWidget -- and load() runs from
            // a Qt slot on panel open and on the Load button, so the throw took the IDE down
            // over a typo. Reported as a syntax error instead, which is what every other
            // malformed-region path here already does.
            try {
                int col = std::stoi(tokens[0]);
                int row = std::stoi(tokens[1]);
                return TileDescriptor{Tile::Index(col, row), type};
            } catch (const std::exception&) {
                return std::nullopt;
            }
        }
        return std::nullopt;
    };

    if (FOEDAG::StringUtils::startsWith(data, "clb")) {
        std::string idxStr = FOEDAG::StringUtils::extractWildcardSegment(data, "clb(*)");
        return extractGridCoord(idxStr, Tile::Type::Clb);
    } else if (FOEDAG::StringUtils::startsWith(data, "bram")) {
        std::string idxStr = FOEDAG::StringUtils::extractWildcardSegment(data, "bram(*)");
        return extractGridCoord(idxStr, Tile::Type::Bram);
    } else if (FOEDAG::StringUtils::startsWith(data, "dsp")) {
        std::string idxStr = FOEDAG::StringUtils::extractWildcardSegment(data, "dsp(*)");
        return extractGridCoord(idxStr, Tile::Type::Dsp);
    }
    return std::nullopt;
};

} // namespace fp_v2
