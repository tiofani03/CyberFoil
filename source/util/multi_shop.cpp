#include "util/multi_shop.hpp"
#include "util/json.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <sstream>

namespace inst::multi_shop {

    namespace {
        std::string ToLowerAscii(std::string s) {
            std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {
                return static_cast<char>(std::tolower(c));
            });
            return s;
        }

        std::string TrimAscii(const std::string& s) {
            std::size_t start = 0;
            while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start])))
                ++start;
            std::size_t end = s.size();
            while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1])))
                --end;
            return s.substr(start, end - start);
        }

        std::string StripQueryAndFragment(const std::string& s) {
            const std::size_t pos = s.find_first_of("?#");
            return pos == std::string::npos ? s : s.substr(0, pos);
        }

        std::string LowerExtOf(const std::string& s) {
            const std::string clean = StripQueryAndFragment(s);
            const std::size_t slash = clean.find_last_of('/');
            const std::size_t dot = clean.find_last_of('.');
            if (dot == std::string::npos || (slash != std::string::npos && dot < slash))
                return {};
            return ToLowerAscii(clean.substr(dot));
        }

        int ItemKindCode(const CatalogItem& item) {
            if (item.appType == 0x81) return 1; // Patch / Update
            if (item.appType == 0x82) return 2; // AddOnContent / DLC
            if (item.hasTitleId && item.titleId != 0) {
                if (IsUpdateTitleId(item.titleId)) return 1;
                if (IsDlcTitleId(item.titleId)) return 2;
                return 0;
            }
            return 0;
        }

        std::string BuildDedupKey(const CatalogItem& item) {
            if (item.hasTitleId && item.titleId != 0) {
                char buf[64];
                const int kind = ItemKindCode(item);
                const std::uint32_t ver = item.hasAppVersion ? item.appVersion : 0;
                std::snprintf(buf, sizeof(buf), "tid:%016llx:%d:%u",
                    static_cast<unsigned long long>(item.titleId), kind, ver);
                return buf;
            }
            std::string clean = ToLowerAscii(TrimAscii(item.name));
            if (clean.empty())
                clean = ToLowerAscii(TrimAscii(item.url));
            return "name:" + clean;
        }

        int MetadataScore(const CatalogItem& item) {
            int score = 0;
            if (item.hasTitleId && item.titleId != 0) score += 8;
            if (item.hasAppVersion) score += 4;
            if (item.hasIconUrl && !item.iconUrl.empty()) score += 2;
            if (item.hasReleaseDate && item.releaseDate > 0) score += 2;
            if (item.size > 0) score += 1;
            return score;
        }

        bool ParseHttpUrl(const std::string& raw, TinfoilLocation& out) {
            std::string s = TrimAscii(raw);
            if (s.rfind("https://", 0) == 0) {
                out.protocol = "https";
                s = s.substr(8);
            } else if (s.rfind("http://", 0) == 0) {
                out.protocol = "http";
                s = s.substr(7);
            } else {
                return false;
            }

            std::string authority;
            const std::size_t slash = s.find('/');
            if (slash == std::string::npos) {
                authority = s;
                out.path = "/";
            } else {
                authority = s.substr(0, slash);
                out.path = s.substr(slash);
                if (out.path.empty()) out.path = "/";
            }

            const std::size_t at = authority.rfind('@');
            if (at != std::string::npos) {
                const std::string creds = authority.substr(0, at);
                authority = authority.substr(at + 1);
                const std::size_t colon = creds.find(':');
                if (colon == std::string::npos) {
                    out.username = creds;
                } else {
                    out.username = creds.substr(0, colon);
                    out.password = creds.substr(colon + 1);
                }
            }

            if (authority.empty())
                return false;

            out.port = (out.protocol == "https") ? 443 : 80;
            const std::size_t portColon = authority.rfind(':');
            if (portColon != std::string::npos && authority.find(']') == std::string::npos) {
                const std::string portStr = authority.substr(portColon + 1);
                if (!portStr.empty() && std::all_of(portStr.begin(), portStr.end(), [](unsigned char c) {
                    return std::isdigit(c) != 0;
                })) {
                    const int p = std::atoi(portStr.c_str());
                    if (p > 0 && p <= 65535) {
                        out.port = p;
                        authority = authority.substr(0, portColon);
                    }
                }
            }

            out.host = authority;
            return !out.host.empty();
        }
    }

    int FormatPriority(const std::string& name, const std::string& url) {
        for (const std::string& candidate : {name, url}) {
            const std::string ext = LowerExtOf(candidate);
            if (ext == ".nsz") return 4;
            if (ext == ".xcz") return 3;
            if (ext == ".nsp") return 2;
            if (ext == ".xci") return 1;
        }
        return 0;
    }

    std::uint64_t BaseTitleIdOf(std::uint64_t titleId) {
        if (IsDlcTitleId(titleId) && (titleId & 0xFFFFULL) >= 0x1000ULL)
            return (titleId - 0x1000ULL) & ~0xFFFULL;
        return titleId & ~0xFFFULL;
    }

    bool IsUpdateTitleId(std::uint64_t titleId) {
        return titleId != 0 && (titleId & 0xFFFULL) == 0x800ULL;
    }

    bool IsDlcTitleId(std::uint64_t titleId) {
        const std::uint64_t low = titleId & 0xFFFULL;
        return titleId != 0 && low != 0 && low != 0x800ULL;
    }

    std::vector<TinfoilLocation> ParseTinfoilLocationsConf(const std::string& jsonText) {
        std::vector<TinfoilLocation> result;
        nlohmann::json root;
        try {
            root = nlohmann::json::parse(jsonText);
        } catch (...) {
            return result;
        }
        if (!root.is_array())
            return result;

        for (const auto& entry : root) {
            std::string rawUrl;
            std::string title;
            bool enabled = true;
            if (entry.is_string()) {
                rawUrl = entry.get<std::string>();
            } else if (entry.is_object()) {
                if (entry.contains("enabled")) {
                    if (entry["enabled"].is_boolean())
                        enabled = entry["enabled"].get<bool>();
                    else if (entry["enabled"].is_number_integer())
                        enabled = entry["enabled"].get<int>() != 0;
                }
                if (!enabled)
                    continue;
                if (entry.contains("url") && entry["url"].is_string())
                    rawUrl = entry["url"].get<std::string>();
                if (entry.contains("title") && entry["title"].is_string())
                    title = entry["title"].get<std::string>();
            } else {
                continue;
            }

            TinfoilLocation loc;
            if (!ParseHttpUrl(rawUrl, loc))
                continue;
            loc.title = title.empty() ? (loc.host + loc.path) : title;
            loc.enabled = enabled;
            result.push_back(std::move(loc));
        }
        return result;
    }

    std::vector<CatalogItem> MergeShopCatalogs(const std::vector<ShopCatalogInput>& shops) {
        struct Candidate {
            CatalogItem item;
            int formatScore = 0;
            int metaScore = 0;
            int shopPriority = 0;
            std::size_t order = 0;
        };

        std::unordered_map<std::string, std::vector<Candidate>> groups;
        std::vector<std::string> groupOrder;
        std::size_t seq = 0;

        for (const auto& shop : shops) {
            for (const auto& rawItem : shop.items) {
                CatalogItem item = rawItem;
                if (item.sourceShopName.empty()) item.sourceShopName = shop.shopName;
                if (item.sourceOriginUrl.empty()) item.sourceOriginUrl = shop.originUrl;
                if (item.sourceUser.empty()) item.sourceUser = shop.user;
                if (item.sourcePass.empty()) item.sourcePass = shop.pass;

                const std::string key = BuildDedupKey(item);
                auto it = groups.find(key);
                if (it == groups.end()) {
                    groupOrder.push_back(key);
                    it = groups.emplace(key, std::vector<Candidate>{}).first;
                }
                it->second.push_back(Candidate{
                    std::move(item),
                    FormatPriority(rawItem.name, rawItem.url),
                    MetadataScore(rawItem),
                    shop.priority,
                    seq++
                });
            }
        }

        std::vector<CatalogItem> merged;
        merged.reserve(groupOrder.size());

        for (const auto& key : groupOrder) {
            auto& cands = groups[key];
            std::sort(cands.begin(), cands.end(), [](const Candidate& a, const Candidate& b) {
                if (a.formatScore != b.formatScore) return a.formatScore > b.formatScore;
                if (a.metaScore != b.metaScore) return a.metaScore > b.metaScore;
                if (a.shopPriority != b.shopPriority) return a.shopPriority > b.shopPriority;
                return a.order < b.order;
            });

            CatalogItem winner = cands.front().item;
            winner.mirrors.clear();
            std::unordered_set<std::string> seenMirrorUrls;
            for (const auto& cand : cands) {
                if (cand.item.url.empty() || !seenMirrorUrls.insert(cand.item.url).second)
                    continue;
                winner.mirrors.push_back(MirrorSource{
                    cand.item.sourceShopName,
                    cand.item.sourceOriginUrl,
                    cand.item.url,
                    cand.item.sourceUser,
                    cand.item.sourcePass,
                    cand.item.size,
                    cand.item.appVersion,
                    cand.item.requestHeaders
                });
                // Backfill missing metadata from lower-priority mirrors
                if (!winner.hasIconUrl && cand.item.hasIconUrl && !cand.item.iconUrl.empty()) {
                    winner.hasIconUrl = true;
                    winner.iconUrl = cand.item.iconUrl;
                }
                if (!winner.hasReleaseDate && cand.item.hasReleaseDate && cand.item.releaseDate > 0) {
                    winner.hasReleaseDate = true;
                    winner.releaseDate = cand.item.releaseDate;
                }
                if (winner.size == 0 && cand.item.size > 0)
                    winner.size = cand.item.size;
            }
            merged.push_back(std::move(winner));
        }
        return merged;
    }

    std::vector<MergedSection> BuildTinfoilSections(
        const std::vector<CatalogItem>& merged,
        const InstalledTitleState& installed
    ) {
        std::vector<CatalogItem> newGames;
        std::unordered_map<std::uint64_t, CatalogItem> bestUpdates;
        std::vector<CatalogItem> newDlcs;

        for (const auto& item : merged) {
            const int kind = ItemKindCode(item);
            if (kind == 0) {
                const std::uint64_t baseId = item.hasTitleId ? BaseTitleIdOf(item.titleId) : 0;
                if (baseId == 0 || installed.baseIds.find(baseId) == installed.baseIds.end())
                    newGames.push_back(item);
            } else if (kind == 1) {
                if (!item.hasTitleId || item.titleId == 0)
                    continue;
                const std::uint64_t baseId = BaseTitleIdOf(item.titleId);
                if (installed.baseIds.find(baseId) == installed.baseIds.end())
                    continue;
                auto instIt = installed.updateVersions.find(baseId);
                const std::uint32_t installedVer = (instIt != installed.updateVersions.end()) ? instIt->second : 0;
                if (item.appVersion <= installedVer)
                    continue;
                auto bestIt = bestUpdates.find(baseId);
                if (bestIt == bestUpdates.end() || item.appVersion > bestIt->second.appVersion)
                    bestUpdates[baseId] = item;
            } else if (kind == 2) {
                if (!item.hasTitleId || item.titleId == 0)
                    continue;
                const std::uint64_t baseId = BaseTitleIdOf(item.titleId);
                if (installed.baseIds.find(baseId) == installed.baseIds.end())
                    continue;
                if (installed.dlcIds.find(item.titleId) != installed.dlcIds.end())
                    continue;
                newDlcs.push_back(item);
            }
        }

        std::sort(newGames.begin(), newGames.end(), [](const CatalogItem& a, const CatalogItem& b) {
            if (a.releaseDate != b.releaseDate) return a.releaseDate > b.releaseDate;
            return ToLowerAscii(a.name) < ToLowerAscii(b.name);
        });

        std::vector<CatalogItem> updates;
        updates.reserve(bestUpdates.size());
        for (auto& kv : bestUpdates)
            updates.push_back(std::move(kv.second));
        std::sort(updates.begin(), updates.end(), [](const CatalogItem& a, const CatalogItem& b) {
            return ToLowerAscii(a.name) < ToLowerAscii(b.name);
        });

        std::sort(newDlcs.begin(), newDlcs.end(), [](const CatalogItem& a, const CatalogItem& b) {
            return ToLowerAscii(a.name) < ToLowerAscii(b.name);
        });

        return {
            {"new_games", "New Games", std::move(newGames)},
            {"updates", "New Updates", std::move(updates)},
            {"dlc", "New DLC", std::move(newDlcs)},
            {"all", "All Games", merged}
        };
    }

    std::string SerializeMergedCache(const std::vector<CatalogItem>& items) {
        nlohmann::json arr = nlohmann::json::array();
        for (const auto& item : items) {
            nlohmann::json j = {
                {"name", item.name},
                {"url", item.url},
                {"indexSourceUrl", item.indexSourceUrl},
                {"iconUrl", item.iconUrl},
                {"requestHeaders", item.requestHeaders},
                {"size", item.size},
                {"titleId", item.titleId},
                {"appVersion", item.appVersion},
                {"releaseDate", item.releaseDate},
                {"appType", item.appType},
                {"hasTitleId", item.hasTitleId},
                {"hasAppVersion", item.hasAppVersion},
                {"hasReleaseDate", item.hasReleaseDate},
                {"hasIconUrl", item.hasIconUrl},
                {"sourceShopName", item.sourceShopName},
                {"sourceOriginUrl", item.sourceOriginUrl}
            };
            nlohmann::json mirrors = nlohmann::json::array();
            for (const auto& m : item.mirrors) {
                mirrors.push_back({
                    {"shopName", m.shopName},
                    {"originUrl", m.originUrl},
                    {"url", m.url},
                    {"size", m.size},
                    {"appVersion", m.appVersion},
                    {"requestHeaders", m.requestHeaders}
                });
            }
            j["mirrors"] = std::move(mirrors);
            arr.push_back(std::move(j));
        }
        return arr.dump();
    }

    std::vector<CatalogItem> DeserializeMergedCache(
        const std::string& jsonText,
        const std::unordered_map<std::string, std::pair<std::string, std::string>>& originCredentials
    ) {
        std::vector<CatalogItem> items;
        nlohmann::json arr;
        try {
            arr = nlohmann::json::parse(jsonText);
        } catch (...) {
            return items;
        }
        if (!arr.is_array())
            return items;

        auto bindCreds = [&](const std::string& origin, std::string& user, std::string& pass) {
            auto it = originCredentials.find(origin);
            if (it != originCredentials.end()) {
                user = it->second.first;
                pass = it->second.second;
            }
        };

        for (const auto& j : arr) {
            if (!j.is_object()) continue;
            CatalogItem item;
            item.name = j.value("name", "");
            item.url = j.value("url", "");
            item.indexSourceUrl = j.value("indexSourceUrl", "");
            item.iconUrl = j.value("iconUrl", "");
            if (j.contains("requestHeaders") && j["requestHeaders"].is_array())
                item.requestHeaders = j["requestHeaders"].get<std::vector<std::string>>();
            item.size = j.value("size", static_cast<std::uint64_t>(0));
            item.titleId = j.value("titleId", static_cast<std::uint64_t>(0));
            item.appVersion = j.value("appVersion", static_cast<std::uint32_t>(0));
            item.releaseDate = j.value("releaseDate", static_cast<std::uint32_t>(0));
            item.appType = j.value("appType", static_cast<std::int32_t>(-1));
            item.hasTitleId = j.value("hasTitleId", false);
            item.hasAppVersion = j.value("hasAppVersion", false);
            item.hasReleaseDate = j.value("hasReleaseDate", false);
            item.hasIconUrl = j.value("hasIconUrl", false);
            item.sourceShopName = j.value("sourceShopName", "");
            item.sourceOriginUrl = j.value("sourceOriginUrl", "");
            bindCreds(item.sourceOriginUrl, item.sourceUser, item.sourcePass);

            if (j.contains("mirrors") && j["mirrors"].is_array()) {
                for (const auto& mj : j["mirrors"]) {
                    if (!mj.is_object()) continue;
                    MirrorSource m;
                    m.shopName = mj.value("shopName", "");
                    m.originUrl = mj.value("originUrl", "");
                    m.url = mj.value("url", "");
                    m.size = mj.value("size", static_cast<std::uint64_t>(0));
                    m.appVersion = mj.value("appVersion", static_cast<std::uint32_t>(0));
                    if (mj.contains("requestHeaders") && mj["requestHeaders"].is_array())
                        m.requestHeaders = mj["requestHeaders"].get<std::vector<std::string>>();
                    bindCreds(m.originUrl, m.user, m.pass);
                    item.mirrors.push_back(std::move(m));
                }
            }
            items.push_back(std::move(item));
        }
        return items;
    }

}
