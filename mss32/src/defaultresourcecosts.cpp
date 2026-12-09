#include "defaultresourcecosts.h"
#include "utils.h"

#include <spdlog/spdlog.h>
#include <fmt/format.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace hooks {
namespace {

struct Bank {
    int gold{};
    int infernal{};
    int life{};
    int death{};
    int runic{};
    int grove{};
};

struct Field {
    std::string name;
    std::size_t offset{};
    std::size_t size{};
};

static std::string upper(std::string value)
{
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char c) {
        return static_cast<char>(std::toupper(c));
    });
    return value;
}

static std::string trim(std::string value)
{
    auto first = value.begin();
    while (first != value.end()
           && std::isspace(static_cast<unsigned char>(*first))) {
        ++first;
    }
    auto last = value.end();
    while (last != first && std::isspace(static_cast<unsigned char>(*(last - 1)))) {
        --last;
    }
    return std::string(first, last);
}

static std::uint16_t readU16(const std::vector<std::uint8_t>& bytes, std::size_t offset)
{
    return static_cast<std::uint16_t>(bytes[offset]
                                      | (static_cast<std::uint16_t>(bytes[offset + 1]) << 8));
}

static std::uint32_t readU32(const std::vector<std::uint8_t>& bytes, std::size_t offset)
{
    return static_cast<std::uint32_t>(bytes[offset]
                                      | (static_cast<std::uint32_t>(bytes[offset + 1]) << 8)
                                      | (static_cast<std::uint32_t>(bytes[offset + 2]) << 16)
                                      | (static_cast<std::uint32_t>(bytes[offset + 3]) << 24));
}

class DbfTable {
public:
    explicit DbfTable(std::filesystem::path path)
        : path_(std::move(path))
    {
    }

    bool load()
    {
        std::ifstream input(path_, std::ios::binary);
        if (!input) {
            spdlog::warn("[ResourceSeed] cannot open {}", path_.string());
            return false;
        }

        bytes_ = std::vector<std::uint8_t>(std::istreambuf_iterator<char>(input),
                                           std::istreambuf_iterator<char>());
        if (bytes_.size() < 32) {
            spdlog::warn("[ResourceSeed] {} is too small to be a DBF", path_.string());
            return false;
        }

        recordCount_ = readU32(bytes_, 4);
        headerLength_ = readU16(bytes_, 8);
        recordLength_ = readU16(bytes_, 10);
        if (headerLength_ < 33 || recordLength_ < 1
            || headerLength_ > bytes_.size()) {
            spdlog::warn("[ResourceSeed] invalid DBF header in {}", path_.string());
            return false;
        }

        std::size_t position = 32;
        std::size_t offset = 1; // byte zero of each record is the deletion flag
        while (position < headerLength_ && bytes_[position] != 0x0D) {
            if (position + 32 > bytes_.size() || position + 32 > headerLength_) {
                spdlog::warn("[ResourceSeed] invalid field descriptor in {}", path_.string());
                return false;
            }

            std::string name;
            for (std::size_t i = 0; i < 11 && bytes_[position + i] != 0; ++i) {
                name.push_back(static_cast<char>(bytes_[position + i]));
            }
            const auto size = static_cast<std::size_t>(bytes_[position + 16]);
            if (name.empty() || size == 0 || offset + size > recordLength_) {
                spdlog::warn("[ResourceSeed] invalid DBF field in {}", path_.string());
                return false;
            }
            fields_.push_back({upper(name), offset, size});
            offset += size;
            position += 32;
        }

        if (position >= headerLength_ || bytes_[position] != 0x0D
            || offset > recordLength_ || recordCount_ > (std::numeric_limits<std::size_t>::max()
                                                          - headerLength_) / recordLength_
            || headerLength_ + static_cast<std::size_t>(recordCount_) * recordLength_
                   > bytes_.size()) {
            spdlog::warn("[ResourceSeed] invalid DBF record area in {}", path_.string());
            return false;
        }

        valid_ = true;
        return true;
    }

    std::size_t rows() const { return recordCount_; }

    bool hasField(const std::string& name) const
    {
        return findField(name) != nullptr;
    }

    std::string value(std::size_t row, const std::string& name) const
    {
        const auto* field = findField(name);
        if (!field || row >= recordCount_) {
            return {};
        }
        const auto base = headerLength_ + row * recordLength_ + field->offset;
        return trim(std::string(reinterpret_cast<const char*>(bytes_.data() + base), field->size));
    }

    bool setValue(std::size_t row, const std::string& name, const std::string& text)
    {
        const auto* field = findField(name);
        if (!field || row >= recordCount_ || text.size() > field->size) {
            return false;
        }
        const auto base = headerLength_ + row * recordLength_ + field->offset;
        std::fill(bytes_.begin() + static_cast<std::ptrdiff_t>(base),
                  bytes_.begin() + static_cast<std::ptrdiff_t>(base + field->size),
                  static_cast<std::uint8_t>(' '));
        std::copy(text.begin(), text.end(), bytes_.begin() + static_cast<std::ptrdiff_t>(base));
        return true;
    }

    bool deleted(std::size_t row) const
    {
        return row >= recordCount_
               || bytes_[headerLength_ + row * recordLength_] == static_cast<std::uint8_t>('*');
    }

    bool writeWithBackup(std::size_t changed)
    {
        if (!changed) {
            return true;
        }

        const auto backup = path_.string() + ".before-resource-seed-dll.bak";
        std::error_code error;
        if (!std::filesystem::exists(backup, error)) {
            std::filesystem::copy_file(path_, backup,
                                       std::filesystem::copy_options::skip_existing, error);
            if (error) {
                spdlog::warn("[ResourceSeed] cannot create backup {}: {}", backup,
                             error.message());
                return false;
            }
        }

        std::ofstream output(path_, std::ios::binary | std::ios::trunc);
        if (!output) {
            spdlog::error("[ResourceSeed] cannot write {}", path_.string());
            return false;
        }
        output.write(reinterpret_cast<const char*>(bytes_.data()),
                     static_cast<std::streamsize>(bytes_.size()));
        if (!output) {
            spdlog::error("[ResourceSeed] write failed for {}", path_.string());
            return false;
        }
        spdlog::info("[ResourceSeed] updated {} rows in {} (backup: {})", changed,
                     path_.filename().string(), backup);
        return true;
    }

private:
    const Field* findField(const std::string& name) const
    {
        const auto wanted = upper(name);
        for (const auto& field : fields_) {
            if (field.name == wanted) {
                return &field;
            }
        }
        return nullptr;
    }

    std::filesystem::path path_;
    std::vector<std::uint8_t> bytes_;
    std::vector<Field> fields_;
    std::uint32_t recordCount_{};
    std::size_t headerLength_{};
    std::size_t recordLength_{};
    bool valid_{};
};

static bool parseBank(const std::string& text, Bank& bank)
{
    bank = {};
    const auto source = trim(text);
    if (source.empty()) {
        return false;
    }

    bool plainNumber = true;
    int plainValue = 0;
    for (const auto character : source) {
        if (!std::isdigit(static_cast<unsigned char>(character))) {
            plainNumber = false;
            break;
        }
        if (plainValue > 100000) {
            plainNumber = false;
            break;
        }
        plainValue = plainValue * 10 + (character - '0');
    }
    if (plainNumber) {
        bank.gold = plainValue;
        return true;
    }

    std::array<bool, 6> seen{};
    std::size_t start = 0;
    while (start < source.size()) {
        const auto end = source.find(':', start);
        const auto part = source.substr(start, end == std::string::npos ? std::string::npos
                                                                          : end - start);
        if (part.size() < 2) {
            return false;
        }
        const auto key = static_cast<char>(std::tolower(static_cast<unsigned char>(part[0])));
        const std::string keys = "gryewb";
        const auto keyPosition = keys.find(key);
        if (keyPosition == std::string::npos || seen[keyPosition]) {
            return false;
        }
        seen[keyPosition] = true;

        int value = 0;
        for (std::size_t i = 1; i < part.size(); ++i) {
            if (!std::isdigit(static_cast<unsigned char>(part[i]))) {
                return false;
            }
            if (value > 100000) {
                return false;
            }
            value = value * 10 + (part[i] - '0');
        }

        switch (key) {
        case 'g': bank.gold = value; break;
        case 'r': bank.infernal = value; break;
        case 'y': bank.life = value; break;
        case 'e': bank.death = value; break;
        case 'w': bank.runic = value; break;
        case 'b': bank.grove = value; break;
        default: return false;
        }

        if (end == std::string::npos) {
            break;
        }
        start = end + 1;
    }
    return true;
}

static std::string formatBank(const Bank& bank)
{
    auto bounded = [](int value) { return std::max(0, std::min(9999, value)); };
    return fmt::format("g{:04d}:r{:04d}:y{:04d}:e{:04d}:w{:04d}:b{:04d}",
                       bounded(bank.gold), bounded(bank.infernal), bounded(bank.life),
                       bounded(bank.death), bounded(bank.runic), bounded(bank.grove));
}

static bool hasExtra(const Bank& bank)
{
    return bank.infernal > 0 || bank.life > 0 || bank.death > 0 || bank.runic > 0
           || bank.grove > 0;
}

static char resourceForRace(std::string race)
{
    race = upper(trim(std::move(race)));
    const auto marker = race.find("RR");
    if (marker != std::string::npos && marker + 6 <= race.size()) {
        const auto code = race[marker + 5];
        switch (code) {
        case '0': return 'y'; // human / neutral
        case '1': return 'w'; // dwarf
        case '2': return 'r'; // heretic
        case '3': return 'e'; // undead
        case '4': return 'y'; // neutral
        case '5': return 'b'; // elf
        default: break;
        }
    }
    return 'y';
}

static std::unordered_map<std::string, char> loadUnitResources(const std::filesystem::path& globals)
{
    std::unordered_map<std::string, char> result;
    DbfTable units(globals / "Gunits.dbf");
    if (!units.load() || !units.hasField("UNIT_ID") || !units.hasField("RACE_ID")) {
        return result;
    }
    for (std::size_t i = 0; i < units.rows(); ++i) {
        if (!units.deleted(i)) {
            result[upper(units.value(i, "UNIT_ID"))] = resourceForRace(units.value(i, "RACE_ID"));
        }
    }
    return result;
}

static std::unordered_map<std::string, char> loadBuildingResources(
    const std::filesystem::path& globals)
{
    std::unordered_map<std::string, std::string> lordRaces;
    DbfTable lords(globals / "Glord.dbf");
    if (lords.load() && lords.hasField("LORD_ID") && lords.hasField("RACE_ID")) {
        for (std::size_t i = 0; i < lords.rows(); ++i) {
            if (!lords.deleted(i)) {
                lordRaces[upper(lords.value(i, "LORD_ID"))] = lords.value(i, "RACE_ID");
            }
        }
    }

    std::unordered_map<std::string, char> result;
    DbfTable buildings(globals / "GbuiList.dbf");
    if (!buildings.load() || !buildings.hasField("BUILD_ID")
        || !buildings.hasField("LORD_ID")) {
        return result;
    }
    for (std::size_t i = 0; i < buildings.rows(); ++i) {
        if (!buildings.deleted(i)) {
            const auto buildId = upper(buildings.value(i, "BUILD_ID"));
            const auto lord = upper(buildings.value(i, "LORD_ID"));
            if (!buildId.empty()) {
                const auto found = lordRaces.find(lord);
                result[buildId] = found == lordRaces.end() ? 'y' : resourceForRace(found->second);
            }
        }
    }
    return result;
}

using ResourceForRow = std::function<char(std::size_t)>;

static bool seedTable(const std::filesystem::path& path,
                      const std::string& field,
                      int amount,
                      const ResourceForRow& resourceForRow,
                      std::size_t& changed)
{
    changed = 0;
    std::error_code existsError;
    if (!std::filesystem::exists(path, existsError)) {
        return !existsError;
    }

    DbfTable table(path);
    if (!table.load() || !table.hasField(field)) {
        spdlog::warn("[ResourceSeed] {} has no {} field", path.string(), field);
        return false;
    }

    for (std::size_t row = 0; row < table.rows(); ++row) {
        if (table.deleted(row)) {
            continue;
        }
        Bank bank;
        if (!parseBank(table.value(row, field), bank) || bank.gold <= 0 || hasExtra(bank)) {
            continue;
        }

        const auto resource = resourceForRow(row);
        switch (resource) {
        case 'r': bank.infernal = amount; break;
        case 'e': bank.death = amount; break;
        case 'w': bank.runic = amount; break;
        case 'b': bank.grove = amount; break;
        case 'y':
        default: bank.life = amount; break;
        }
        const auto encoded = formatBank(bank);
        if (!table.setValue(row, field, encoded)) {
            spdlog::warn("[ResourceSeed] {} field {} is too short for {}",
                         path.string(), field, encoded);
            return false;
        }
        ++changed;
    }
    return table.writeWithBackup(changed);
}

struct RuntimeUnitCosts
{
    game::Bank enroll{};
    game::Bank revive{};
    game::Bank heal{};
    game::Bank training{};
    bool hasEnroll{};
    bool hasRevive{};
    bool hasHeal{};
    bool hasTraining{};
};

struct RuntimePriceCache
{
    std::unordered_map<std::string, game::Bank> buildings;
    std::unordered_map<std::string, RuntimeUnitCosts> units;
    std::unordered_map<std::string, game::Bank> spellCasting;
    std::unordered_map<std::string, game::Bank> spellPurchase;
    std::unordered_map<std::string, game::Bank> spellResearch;
    std::unordered_map<std::string, game::Bank> spellResearchFirst;
    std::unordered_set<std::string> spellResearchAmbiguous;
    std::unordered_map<std::string, game::Bank> cities;
};

static std::string spellResearchKey(std::string lordId, std::string spellId)
{
    lordId = upper(trim(std::move(lordId)));
    spellId = upper(trim(std::move(spellId)));
    return lordId + '\x1f' + spellId;
}

static game::Bank toGameBank(const Bank& bank)
{
    return game::Bank{static_cast<std::int16_t>(std::clamp(bank.infernal, 0, 9999)),
                      static_cast<std::int16_t>(std::clamp(bank.life, 0, 9999)),
                      static_cast<std::int16_t>(std::clamp(bank.death, 0, 9999)),
                      static_cast<std::int16_t>(std::clamp(bank.runic, 0, 9999)),
                      static_cast<std::int16_t>(std::clamp(bank.grove, 0, 9999)),
                      static_cast<std::int16_t>(std::clamp(bank.gold, 0, 9999))};
}

static bool readGameBank(const DbfTable& table,
                         std::size_t row,
                         const std::string& field,
                         game::Bank& result)
{
    Bank bank;
    if (!parseBank(table.value(row, field), bank)) {
        return false;
    }
    result = toGameBank(bank);
    return true;
}

static RuntimePriceCache loadRuntimePriceCache()
{
    RuntimePriceCache cache;
    const auto& globals = globalsFolder();

    DbfTable buildings(globals / "Gbuild.DBF");
    if (buildings.load() && buildings.hasField("BUILD_ID") && buildings.hasField("COST")) {
        for (std::size_t row = 0; row < buildings.rows(); ++row) {
            if (buildings.deleted(row)) {
                continue;
            }
            game::Bank cost{};
            const auto id = upper(buildings.value(row, "BUILD_ID"));
            if (!id.empty() && readGameBank(buildings, row, "COST", cost)) {
                cache.buildings[id] = cost;
            }
        }
    }

    DbfTable units(globals / "Gunits.dbf");
    if (units.load() && units.hasField("UNIT_ID")) {
        for (std::size_t row = 0; row < units.rows(); ++row) {
            if (units.deleted(row)) {
                continue;
            }
            const auto id = upper(units.value(row, "UNIT_ID"));
            if (id.empty()) {
                continue;
            }
            auto& costs = cache.units[id];
            if (units.hasField("ENROLL_C")) {
                costs.hasEnroll = readGameBank(units, row, "ENROLL_C", costs.enroll);
            }
            if (units.hasField("REVIVE_C")) {
                costs.hasRevive = readGameBank(units, row, "REVIVE_C", costs.revive);
            }
            if (units.hasField("HEAL_C")) {
                costs.hasHeal = readGameBank(units, row, "HEAL_C", costs.heal);
            }
            if (units.hasField("TRAINING_C")) {
                costs.hasTraining = readGameBank(units, row, "TRAINING_C", costs.training);
            }
        }
    }

    DbfTable spells(globals / "Gspells.dbf");
    if (spells.load() && spells.hasField("SPELL_ID")) {
        for (std::size_t row = 0; row < spells.rows(); ++row) {
            if (spells.deleted(row)) {
                continue;
            }
            const auto id = upper(spells.value(row, "SPELL_ID"));
            if (id.empty()) {
                continue;
            }
            game::Bank cost{};
            if (spells.hasField("CASTING_C")
                && readGameBank(spells, row, "CASTING_C", cost)) {
                cache.spellCasting[id] = cost;
            }
            if (spells.hasField("BUY_C") && readGameBank(spells, row, "BUY_C", cost)) {
                cache.spellPurchase[id] = cost;
            }
        }
    }

    DbfTable spellResearch(globals / "GspellR.dbf");
    if (spellResearch.load() && spellResearch.hasField("LORD_ID")
        && spellResearch.hasField("SPELL_ID") && spellResearch.hasField("RESEARCH")) {
        for (std::size_t row = 0; row < spellResearch.rows(); ++row) {
            if (spellResearch.deleted(row)) {
                continue;
            }
            const auto lordId = upper(trim(spellResearch.value(row, "LORD_ID")));
            const auto spellId = upper(trim(spellResearch.value(row, "SPELL_ID")));
            if (lordId.empty() || spellId.empty()) {
                continue;
            }
            game::Bank cost{};
            if (!readGameBank(spellResearch, row, "RESEARCH", cost)) {
                continue;
            }

            if (cache.spellResearchFirst.find(spellId)
                == cache.spellResearchFirst.end()) {
                cache.spellResearchFirst.emplace(spellId, cost);
            }

            const auto key = spellResearchKey(lordId, spellId);
            if (cache.spellResearchAmbiguous.find(key)
                != cache.spellResearchAmbiguous.end()) {
                continue;
            }
            const auto [existing, inserted] = cache.spellResearch.emplace(key, cost);
            if (!inserted) {
                cache.spellResearch.erase(existing);
                cache.spellResearchAmbiguous.insert(key);
            }
        }
    }

    DbfTable cities(globals / "GcityInf.dbf");
    if (cities.load() && cities.hasField("RACE_ID") && cities.hasField("SIZE")
        && cities.hasField("GROWTH")) {
        for (std::size_t row = 0; row < cities.rows(); ++row) {
            if (cities.deleted(row)) {
                continue;
            }
            const auto race = upper(cities.value(row, "RACE_ID"));
            const auto size = trim(cities.value(row, "SIZE"));
            if (race.empty() || size.empty()) {
                continue;
            }
            game::Bank cost{};
            if (readGameBank(cities, row, "GROWTH", cost)) {
                cache.cities[race + "|" + size] = cost;
            }
        }
    }

    spdlog::info("[ResourceSeed] runtime price cache buildings={} units={} spells={} purchase={} research={} cities={}",
                 cache.buildings.size(), cache.units.size(), cache.spellCasting.size(),
                 cache.spellPurchase.size(), cache.spellResearch.size(), cache.cities.size());
    for (const auto& [spellId, cost] : cache.spellCasting) {
        if (cost.gold > 0) {
        }
    }
    for (const auto& [spellId, cost] : cache.spellPurchase) {
        if (cost.gold > 0) {
        }
    }
    for (const auto& [key, cost] : cache.spellResearch) {
        if (cost.gold > 0) {
        }
    }
    return cache;
}

static const RuntimePriceCache& runtimePriceCache()
{
    static RuntimePriceCache cache;
    static std::once_flag loaded;
    std::call_once(loaded, [] { cache = loadRuntimePriceCache(); });
    return cache;
}

} // namespace

bool seedDefaultResourceCosts(const std::filesystem::path& globalsPath)
{
    try {
        if (!std::filesystem::is_directory(globalsPath)) {
            spdlog::warn("[ResourceSeed] Globals folder is missing: {}", globalsPath.string());
            return false;
        }

        spdlog::info("[ResourceSeed] auto-fill DBF folder={}", globalsPath.string());

        const auto unitResources = loadUnitResources(globalsPath);
        const auto buildingResources = loadBuildingResources(globalsPath);

        std::vector<char> unitResourcesByRow;
        DbfTable units(globalsPath / "Gunits.dbf");
        if (units.load() && units.hasField("UNIT_ID")) {
            unitResourcesByRow.reserve(units.rows());
            for (std::size_t i = 0; i < units.rows(); ++i) {
                const auto id = upper(units.value(i, "UNIT_ID"));
                const auto found = unitResources.find(id);
                unitResourcesByRow.push_back(found == unitResources.end() ? 'y' : found->second);
            }
        }
        const auto unitResource = [&unitResourcesByRow](std::size_t row) {
            return row < unitResourcesByRow.size() ? unitResourcesByRow[row] : 'y';
        };

        DbfTable items(globalsPath / "GItem.DBF");
        std::unordered_map<std::size_t, char> itemResources;
        if (items.load() && items.hasField("UNIT_ID")) {
            for (std::size_t i = 0; i < items.rows(); ++i) {
                const auto unitId = upper(items.value(i, "UNIT_ID"));
                const auto found = unitResources.find(unitId);
                itemResources[i] = found == unitResources.end() ? 'y' : found->second;
            }
        }

        DbfTable buildings(globalsPath / "Gbuild.DBF");
        std::unordered_map<std::size_t, char> buildResources;
        if (buildings.load() && buildings.hasField("BUILD_ID")) {
            for (std::size_t i = 0; i < buildings.rows(); ++i) {
                const auto buildId = upper(buildings.value(i, "BUILD_ID"));
                const auto found = buildingResources.find(buildId);
                buildResources[i] = found == buildingResources.end() ? 'y' : found->second;
            }
        }

        std::size_t itemsChanged{}, buildingsChanged{}, spellsCastingChanged{}, spellsBuyChanged{},
            enrollChanged{}, reviveChanged{}, healChanged{}, trainingChanged{}, dynamicEnrollChanged{},
            dynamicReviveChanged{}, dynamicHealChanged{}, dynamicTrainingChanged{}, cityChanged{};
        bool success = true;
        success = seedTable(globalsPath / "GItem.DBF", "VALUE", 50,
                            [&itemResources](std::size_t row) {
                                const auto found = itemResources.find(row);
                                return found == itemResources.end() ? 'y' : found->second;
                            },
                            itemsChanged)
                   && success;
        success = seedTable(globalsPath / "Gbuild.DBF", "COST", 25,
                            [&buildResources](std::size_t row) {
                                const auto found = buildResources.find(row);
                                return found == buildResources.end() ? 'y' : found->second;
                            },
                            buildingsChanged)
                   && success;
        DbfTable spells(globalsPath / "Gspells.dbf");
        std::unordered_map<std::size_t, char> spellResources;
        if (spells.load() && spells.hasField("UNIT_ID")) {
            for (std::size_t i = 0; i < spells.rows(); ++i) {
                const auto unitId = upper(spells.value(i, "UNIT_ID"));
                const auto found = unitResources.find(unitId);
                spellResources[i] = found == unitResources.end() ? 'y' : found->second;
            }
        }
        const auto spellResource = [&spellResources](std::size_t row) {
            const auto found = spellResources.find(row);
            return found == spellResources.end() ? 'y' : found->second;
        };
        success = seedTable(globalsPath / "Gspells.dbf", "CASTING_C", 25, spellResource,
                            spellsCastingChanged)
                   && success;
        success = seedTable(globalsPath / "Gspells.dbf", "BUY_C", 50, spellResource,
                            spellsBuyChanged)
                   && success;
        success = seedTable(globalsPath / "Gunits.dbf", "ENROLL_C", 50, unitResource,
                            enrollChanged)
                   && success;
        success = seedTable(globalsPath / "Gunits.dbf", "REVIVE_C", 25, unitResource,
                            reviveChanged)
                   && success;
        success = seedTable(globalsPath / "Gunits.dbf", "HEAL_C", 25, unitResource, healChanged)
                   && success;
        success = seedTable(globalsPath / "Gunits.dbf", "TRAINING_C", 25, unitResource,
                            trainingChanged)
                   && success;
        const auto defaultResource = [](std::size_t) { return 'y'; };
        success = seedTable(globalsPath / "GDynUpgr.dbf", "ENROLL_C", 50, defaultResource,
                            dynamicEnrollChanged)
                   && success;
        success = seedTable(globalsPath / "GDynUpgr.dbf", "REVIVE_C", 25, defaultResource,
                            dynamicReviveChanged)
                   && success;
        success = seedTable(globalsPath / "GDynUpgr.dbf", "HEAL_C", 25, defaultResource,
                            dynamicHealChanged)
                   && success;
        success = seedTable(globalsPath / "GDynUpgr.dbf", "TRAINING_C", 25, defaultResource,
                            dynamicTrainingChanged)
                   && success;

        DbfTable city(globalsPath / "GcityInf.dbf");
        std::unordered_map<std::size_t, char> cityResources;
        if (city.load() && city.hasField("RACE_ID")) {
            for (std::size_t i = 0; i < city.rows(); ++i) {
                cityResources[i] = resourceForRace(city.value(i, "RACE_ID"));
            }
        }
        success = seedTable(globalsPath / "GcityInf.dbf", "GROWTH", 25,
                            [&cityResources](std::size_t row) {
                                const auto found = cityResources.find(row);
                                return found == cityResources.end() ? 'y' : found->second;
                            },
                            cityChanged)
                   && success;

        spdlog::info("[ResourceSeed] items={} buildings={} spells_cast={} spells_buy={} enroll={} "
                     "revive={} heal={} training={} dyn_enroll={} dyn_revive={} dyn_heal={} "
                     "dyn_training={} city={}",
                     itemsChanged, buildingsChanged, spellsCastingChanged, spellsBuyChanged,
                     enrollChanged, reviveChanged, healChanged, trainingChanged,
                     dynamicEnrollChanged, dynamicReviveChanged, dynamicHealChanged,
                     dynamicTrainingChanged, cityChanged);
        return success;
    } catch (const std::exception& error) {
        spdlog::error("[ResourceSeed] unexpected error: {}", error.what());
        return false;
    } catch (...) {
        spdlog::error("[ResourceSeed] unexpected non-standard error");
        return false;
    }
}

bool lookupBuildingResourceCost(const std::string& buildingId, game::Bank& result)
{
    const auto& cache = runtimePriceCache();
    const auto found = cache.buildings.find(upper(buildingId));
    if (found == cache.buildings.end()) {
        return false;
    }
    result = found->second;
    return true;
}

bool lookupUnitResourceCost(const std::string& unitId,
                            ResourceCostKind kind,
                            game::Bank& result)
{
    const auto& cache = runtimePriceCache();
    const auto found = cache.units.find(upper(unitId));
    if (found == cache.units.end()) {
        return false;
    }
    const auto& costs = found->second;
    switch (kind) {
    case ResourceCostKind::Enroll:
        if (!costs.hasEnroll) return false;
        result = costs.enroll;
        return true;
    case ResourceCostKind::Revive:
        if (!costs.hasRevive) return false;
        result = costs.revive;
        return true;
    case ResourceCostKind::Heal:
        if (!costs.hasHeal) return false;
        result = costs.heal;
        return true;
    case ResourceCostKind::Training:
        if (!costs.hasTraining) return false;
        result = costs.training;
        return true;
    }
    return false;
}

bool lookupUnitEnrollResourceCostByGold(int gold, game::Bank& result)
{
    if (gold < 0) {
        return false;
    }

    const auto& cache = runtimePriceCache();
    const game::Bank* match = nullptr;
    for (const auto& entry : cache.units) {
        const auto& costs = entry.second;
        if (!costs.hasEnroll || costs.enroll.gold != gold)
            continue;
        const auto& candidate = costs.enroll;
        if (!candidate.infernalMana && !candidate.lifeMana && !candidate.deathMana
            && !candidate.runicMana && !candidate.groveMana) {
            continue;
        }
        if (!match) {
            match = &candidate;
            continue;
        }
        if (*match != candidate)
            break;
    }
    if (!match)
        return false;
    result = *match;
    return true;
}

bool lookupSpellResourceCost(const std::string& spellId,
                             bool purchase,
                             game::Bank& result)
{
    const auto& cache = runtimePriceCache();
    const auto& prices = purchase ? cache.spellPurchase : cache.spellCasting;
    const auto found = prices.find(upper(spellId));
    if (found == prices.end()) {
        return false;
    }
    result = found->second;
    return true;
}

bool lookupSpellResearchResourceCost(const std::string& spellId,
                                     const std::string& lordId,
                                     game::Bank& result)
{
    const auto normalizedSpell = upper(trim(spellId));
    if (normalizedSpell.empty()) {
        return false;
    }

    const auto& cache = runtimePriceCache();
    const auto normalizedLord = upper(trim(lordId));
    if (normalizedLord.empty()) {
        const auto found = cache.spellResearchFirst.find(normalizedSpell);
        if (found == cache.spellResearchFirst.end()) {
            return false;
        }
        result = found->second;
        return true;
    }

    const auto key = spellResearchKey(normalizedLord, normalizedSpell);
    if (cache.spellResearchAmbiguous.find(key) != cache.spellResearchAmbiguous.end()) {
        return false;
    }
    const auto found = cache.spellResearch.find(key);
    if (found == cache.spellResearch.end()) {
        return false;
    }
    result = found->second;
    return true;
}

std::vector<std::string> listSpellIds()
{
    const auto& cache = runtimePriceCache();
    std::vector<std::string> ids;
    ids.reserve(cache.spellCasting.size() + cache.spellPurchase.size());
    for (const auto& entry : cache.spellCasting)
        ids.push_back(entry.first);
    for (const auto& entry : cache.spellPurchase) {
        if (cache.spellCasting.find(entry.first) == cache.spellCasting.end())
            ids.push_back(entry.first);
    }
    std::sort(ids.begin(), ids.end());
    return ids;
}

bool lookupCityResourceCost(const std::string& raceId, int tier, game::Bank& result)
{
    const auto& cache = runtimePriceCache();
    const auto key = upper(raceId) + "|" + std::to_string(tier);
    const auto found = cache.cities.find(key);
    if (found == cache.cities.end()) {
        return false;
    }
    result = found->second;
    return true;
}

} // namespace hooks
