#include "util/multi_shop.hpp"
#include <cassert>
#include <iostream>
#include <string>
#include <unordered_map>
#include <vector>

using namespace inst::multi_shop;

namespace {

    void testLocationsParser() {
        const std::string json = R"([
            "sdmc:/",
            "usb:/",
            "https://demo_user:demo_pass@shop-a.example.com/NSP/index.json",
            {"url": "https://disabled.example.com/", "title": "Disabled", "enabled": 0},
            {"url": "https://shop-b.example.com:8443/catalog", "title": "Shop B", "enabled": 1}
        ])";

        const auto locs = ParseTinfoilLocationsConf(json);
        assert(locs.size() == 2);

        assert(locs[0].protocol == "https");
        assert(locs[0].host == "shop-a.example.com");
        assert(locs[0].port == 443);
        assert(locs[0].path == "/NSP/index.json");
        assert(locs[0].username == "demo_user");
        assert(locs[0].password == "demo_pass");

        assert(locs[1].protocol == "https");
        assert(locs[1].host == "shop-b.example.com");
        assert(locs[1].port == 8443);
        assert(locs[1].path == "/catalog");
        assert(locs[1].title == "Shop B");
        assert(locs[1].username.empty());
    }

    void testMergeDeduplicationAndPerShopCredentials() {
        CatalogItem nspItem;
        nspItem.name = "Hades II [0100123456780000][v0].nsp";
        nspItem.url = "https://shop-a.example.com/NSP/hades2.nsp";
        nspItem.titleId = 0x0100123456780000ULL;
        nspItem.hasTitleId = true;
        nspItem.size = 4000000000ULL;

        CatalogItem nszItem;
        nszItem.name = "Hades II [0100123456780000][v0].nsz";
        nszItem.url = "https://shop-b.example.com/NSZ/hades2.nsz";
        nszItem.titleId = 0x0100123456780000ULL;
        nszItem.hasTitleId = true;
        nszItem.size = 2100000000ULL;
        nszItem.hasIconUrl = true;
        nszItem.iconUrl = "https://shop-b.example.com/icons/hades2.jpg";

        ShopCatalogInput shopA{"Shop A", "https://shop-a.example.com", "user_a", "pass_a", 10, {nspItem}};
        ShopCatalogInput shopB{"Shop B", "https://shop-b.example.com", "user_b", "pass_b", 5, {nszItem}};

        const auto merged = MergeShopCatalogs({shopA, shopB});
        assert(merged.size() == 1);
        // NSZ wins over NSP
        assert(merged[0].url == nszItem.url);
        assert(merged[0].sourceShopName == "Shop B");
        assert(merged[0].sourceUser == "user_b");
        assert(merged[0].sourcePass == "pass_b");
        assert(merged[0].mirrors.size() == 2);
        assert(merged[0].mirrors[0].user == "user_b");
        assert(merged[0].mirrors[1].user == "user_a");
        assert(merged[0].mirrors[1].pass == "pass_a");
    }

    void testBuildTinfoilSections() {
        CatalogItem newBase;
        newBase.name = "New Game [0100AAAA00000000].nsp";
        newBase.url = "https://shop.example.com/new.nsp";
        newBase.titleId = 0x0100AAAA00000000ULL;
        newBase.hasTitleId = true;
        newBase.releaseDate = 20261201;
        newBase.hasReleaseDate = true;

        CatalogItem installedBase;
        installedBase.name = "Owned Game [0100BBBB00000000].nsp";
        installedBase.url = "https://shop.example.com/owned.nsp";
        installedBase.titleId = 0x0100BBBB00000000ULL;
        installedBase.hasTitleId = true;

        CatalogItem updOld;
        updOld.name = "Owned Game Update v65536";
        updOld.url = "https://shop.example.com/upd1.nsp";
        updOld.titleId = 0x0100BBBB00000800ULL;
        updOld.hasTitleId = true;
        updOld.appVersion = 65536;
        updOld.hasAppVersion = true;

        CatalogItem updNew;
        updNew.name = "Owned Game Update v131072";
        updNew.url = "https://shop.example.com/upd2.nsz";
        updNew.titleId = 0x0100BBBB00000800ULL;
        updNew.hasTitleId = true;
        updNew.appVersion = 131072;
        updNew.hasAppVersion = true;

        CatalogItem dlcInstalled;
        dlcInstalled.name = "Owned DLC 1";
        dlcInstalled.url = "https://shop.example.com/dlc1.nsp";
        dlcInstalled.titleId = 0x0100BBBB00001001ULL;
        dlcInstalled.hasTitleId = true;

        CatalogItem dlcNew;
        dlcNew.name = "Owned DLC 2";
        dlcNew.url = "https://shop.example.com/dlc2.nsp";
        dlcNew.titleId = 0x0100BBBB00001002ULL;
        dlcNew.hasTitleId = true;

        InstalledTitleState installed;
        installed.baseIds.insert(0x0100BBBB00000000ULL);
        installed.updateVersions[0x0100BBBB00000000ULL] = 65536;
        installed.dlcIds.insert(0x0100BBBB00001001ULL);

        const auto sections = BuildTinfoilSections(
            {newBase, installedBase, updOld, updNew, dlcInstalled, dlcNew},
            installed
        );
        assert(sections.size() == 4);
        assert(sections[0].id == "new_games" && sections[0].items.size() == 1);
        assert(sections[0].items[0].titleId == 0x0100AAAA00000000ULL);

        assert(sections[1].id == "updates" && sections[1].items.size() == 1);
        assert(sections[1].items[0].appVersion == 131072);

        assert(sections[2].id == "dlc" && sections[2].items.size() == 1);
        assert(sections[2].items[0].titleId == 0x0100BBBB00001002ULL);

        assert(sections[3].id == "all" && sections[3].items.size() == 6);
    }

    void testCacheNeverPersistsPasswords() {
        CatalogItem item;
        item.name = "Test Game";
        item.url = "https://shop-a.example.com/game.nsz";
        item.sourceShopName = "Shop A";
        item.sourceOriginUrl = "https://shop-a.example.com";
        item.sourceUser = "secret_user";
        item.sourcePass = "super_secret_pw";
        item.mirrors.push_back({
            "Shop A", "https://shop-a.example.com", item.url, "secret_user", "super_secret_pw", 123, 0, {}
        });

        const std::string serialized = SerializeMergedCache({item});
        assert(serialized.find("super_secret_pw") == std::string::npos);
        assert(serialized.find("secret_user") == std::string::npos);

        std::unordered_map<std::string, std::pair<std::string, std::string>> creds;
        creds["https://shop-a.example.com"] = {"secret_user", "super_secret_pw"};

        const auto restored = DeserializeMergedCache(serialized, creds);
        assert(restored.size() == 1);
        assert(restored[0].sourceUser == "secret_user");
        assert(restored[0].sourcePass == "super_secret_pw");
        assert(restored[0].mirrors.size() == 1);
        assert(restored[0].mirrors[0].user == "secret_user");
        assert(restored[0].mirrors[0].pass == "super_secret_pw");
    }

}

int main() {
    testLocationsParser();
    testMergeDeduplicationAndPerShopCredentials();
    testBuildTinfoilSections();
    testCacheNeverPersistsPasswords();
    std::cout << "All multi_shop_tests passed!" << std::endl;
    return 0;
}
