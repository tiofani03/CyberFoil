#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace inst::multi_shop {

    struct MirrorSource {
        std::string shopName;
        std::string originUrl;
        std::string url;
        std::string user;
        std::string pass;
        std::uint64_t size = 0;
        std::uint32_t appVersion = 0;
        std::vector<std::string> requestHeaders;
    };

    struct CatalogItem {
        std::string name;
        std::string url;
        std::string indexSourceUrl;
        std::string iconUrl;
        std::vector<std::string> requestHeaders;
        std::uint64_t size = 0;
        std::uint64_t titleId = 0;
        std::uint32_t appVersion = 0;
        std::uint32_t releaseDate = 0;
        std::int32_t appType = -1;
        bool hasTitleId = false;
        bool hasAppVersion = false;
        bool hasReleaseDate = false;
        bool hasIconUrl = false;
        std::string sourceShopName;
        std::string sourceOriginUrl;
        std::string sourceUser;
        std::string sourcePass;
        std::vector<MirrorSource> mirrors;
    };

    struct ShopCatalogInput {
        std::string shopName;
        std::string originUrl;
        std::string user;
        std::string pass;
        int priority = 0;
        std::vector<CatalogItem> items;
    };

    struct ShopStatus {
        std::string shopName;
        std::string originUrl;
        bool ok = false;
        std::size_t itemCount = 0;
        std::string error;
    };

    struct TinfoilLocation {
        std::string protocol;
        std::string host;
        int port = 443;
        std::string path;
        std::string username;
        std::string password;
        std::string title;
        bool enabled = true;
    };

    struct InstalledTitleState {
        std::unordered_set<std::uint64_t> baseIds;
        std::unordered_map<std::uint64_t, std::uint32_t> updateVersions;
        std::unordered_set<std::uint64_t> dlcIds;
    };

    struct MergedSection {
        std::string id;
        std::string title;
        std::vector<CatalogItem> items;
    };

    int FormatPriority(const std::string& name, const std::string& url);
    std::uint64_t BaseTitleIdOf(std::uint64_t titleId);
    bool IsUpdateTitleId(std::uint64_t titleId);
    bool IsDlcTitleId(std::uint64_t titleId);

    std::vector<TinfoilLocation> ParseTinfoilLocationsConf(const std::string& jsonText);
    std::vector<CatalogItem> MergeShopCatalogs(const std::vector<ShopCatalogInput>& shops);
    std::vector<MergedSection> BuildTinfoilSections(
        const std::vector<CatalogItem>& merged,
        const InstalledTitleState& installed
    );

    // Persists merged catalog to JSON WITHOUT writing passwords to disk.
    std::string SerializeMergedCache(const std::vector<CatalogItem>& items);
    std::vector<CatalogItem> DeserializeMergedCache(
        const std::string& jsonText,
        const std::unordered_map<std::string, std::pair<std::string, std::string>>& originCredentials
    );

}
