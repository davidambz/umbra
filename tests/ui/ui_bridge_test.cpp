// Umbra
// Copyright (C) 2026 David Ambrozio
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

#include "ui/ui_bridge.h"

#include <gtest/gtest.h>

#include <fstream>
#include <nlohmann/json.hpp>

namespace fs = std::filesystem;
using json = nlohmann::json;
using umbra::IUiBridgeHost;
using umbra::LibraryManager;
using umbra::MonitorInfo;
using umbra::Settings;
using umbra::UiBridge;
using umbra::UpdateCheckResult;
using umbra::WallpaperType;

namespace {

class FakeUiBridgeHost : public IUiBridgeHost {
   public:
    explicit FakeUiBridgeHost(fs::path storageRoot) : library_(std::move(storageRoot)) {
        monitors_ = {
            MonitorInfo{
                .id = "primary", .x = 0, .y = 0, .width = 1920, .height = 1080, .isPrimary = true},
            MonitorInfo{.id = "secondary", .x = 1920, .y = 0, .width = 1920, .height = 1080},
        };
    }

    Settings& settings() override { return settings_; }
    LibraryManager& library() override { return library_; }
    std::vector<MonitorInfo> monitors() override { return monitors_; }
    std::string currentTheme() override { return theme_; }
    std::string currentLanguage() override { return language_; }

    void persistSettings() override { persistCount_++; }
    void persistSettingsAndRebuildMonitorHosts() override {
        persistCount_++;
        rebuildCount_++;
    }

    fs::path pickImportSource(WallpaperType /*type*/) override { return nextPickResult_; }

    std::string currentVersion() override { return version_; }
    UpdateCheckResult checkForUpdate() override { return nextUpdateCheckResult_; }
    bool applyUpdate(const std::string& downloadUrl) override {
        lastApplyUpdateDownloadUrl_ = downloadUrl;
        applyUpdateCallCount_++;
        return applyUpdateShouldSucceed_;
    }

    // Stands in for the real Windows-only ThumbnailGenerator: writes a
    // fake PNG at the convention path if generateThumbnailShouldSucceed_
    // is set, so tests can verify importWallpaper's response actually
    // carries a thumbnailUrl once this hook has run — same as it would
    // after a real Media Foundation/WIC-backed generation.
    void generateThumbnail(const std::string& title, WallpaperType type,
                           const fs::path& contentDir) override {
        generateThumbnailCallCount_++;
        lastThumbnailTitle_ = title;
        lastThumbnailType_ = type;
        lastThumbnailContentDir_ = contentDir;
        if (generateThumbnailShouldSucceed_) {
            std::ofstream thumbnail(library_.thumbnailPathForTitle(title), std::ios::binary);
            thumbnail << "fake png bytes";
        }
    }

    bool startUrlDownload(const std::string& url) override {
        if (downloadBusy_) {
            return false;
        }
        startedUrls_.push_back(url);
        download_ = umbra::DownloadStatus{};
        download_.phase = umbra::DownloadPhase::Downloading;
        downloadBusy_ = true;
        return true;
    }
    umbra::DownloadStatus urlDownloadStatus() override { return download_; }
    void cancelUrlDownload() override { cancelCount_++; }
    void discardUrlDownload() override {
        if (download_.phase == umbra::DownloadPhase::Downloading ||
            download_.phase == umbra::DownloadPhase::PreparingTools ||
            download_.phase == umbra::DownloadPhase::Processing) {
            return;
        }
        discardCount_++;
        download_ = umbra::DownloadStatus{};
        downloadBusy_ = false;
    }

    Settings settings_;
    LibraryManager library_;
    umbra::DownloadStatus download_;
    bool downloadBusy_ = false;
    std::vector<std::string> startedUrls_;
    int cancelCount_ = 0;
    int discardCount_ = 0;
    std::vector<MonitorInfo> monitors_;
    std::string theme_ = "dark";
    std::string language_ = "en";
    std::string version_ = "0.1.0";
    UpdateCheckResult nextUpdateCheckResult_;
    std::string lastApplyUpdateDownloadUrl_;
    int applyUpdateCallCount_ = 0;
    bool applyUpdateShouldSucceed_ = true;
    fs::path nextPickResult_;
    int persistCount_ = 0;
    int rebuildCount_ = 0;
    int generateThumbnailCallCount_ = 0;
    std::string lastThumbnailTitle_;
    WallpaperType lastThumbnailType_ = WallpaperType::Video;
    fs::path lastThumbnailContentDir_;
    bool generateThumbnailShouldSucceed_ = false;
};

class UiBridgeTest : public ::testing::Test {
   protected:
    void SetUp() override {
        const std::string testName = testing::UnitTest::GetInstance()->current_test_info()->name();
        root_ = fs::temp_directory_path() / fs::path("umbra_ui_bridge_test_" + testName);
        fs::remove_all(root_);
        fs::create_directories(root_);
        host_ = std::make_unique<FakeUiBridgeHost>(root_ / "storage");
        bridge_ = std::make_unique<UiBridge>(*host_);
    }

    void TearDown() override { fs::remove_all(root_); }

    fs::path writeSourceFile(const std::string& name, const std::string& contents) {
        const fs::path path = root_ / name;
        std::ofstream file(path, std::ios::binary);
        file << contents;
        return path;
    }

    json call(const std::string& method, json params = json::object(), int id = 1) {
        const json request{{"id", id}, {"method", method}, {"params", std::move(params)}};
        return json::parse(bridge_->handleRequest(request.dump()));
    }

    fs::path root_;
    std::unique_ptr<FakeUiBridgeHost> host_;
    std::unique_ptr<UiBridge> bridge_;
};

}  // namespace

TEST_F(UiBridgeTest, GetMonitorsReturnsEveryMonitor) {
    const json response = call("getMonitors");
    ASSERT_TRUE(response.contains("result"));
    EXPECT_EQ(response["result"].size(), 2u);
    EXPECT_EQ(response["result"][0]["id"], "primary");
}

TEST_F(UiBridgeTest, GetMonitorsReturnsCanonicalOrderEvenWhenTheHostEnumeratesThemDifferently) {
    // The OS is under no obligation to enumerate the primary monitor
    // first — the frontend derives each monitor's displayIndex from this
    // array's position (canonical order: primary first, then ascending
    // x/y), a purely presentational ordering unrelated to how
    // assignSingle/clearAssignment/etc. match assignments (by stable
    // monitor id).
    host_->monitors_ = {
        MonitorInfo{.id = "secondary", .x = 1920, .y = 0, .width = 1920, .height = 1080},
        MonitorInfo{
            .id = "primary", .x = 0, .y = 0, .width = 1920, .height = 1080, .isPrimary = true},
    };

    const json response = call("getMonitors")["result"];

    ASSERT_EQ(response.size(), 2u);
    EXPECT_EQ(response[0]["id"], "primary");
    EXPECT_EQ(response[1]["id"], "secondary");
}

TEST_F(UiBridgeTest, GetAssignmentIsNoneWhenNothingIsAssigned) {
    const json response = call("getAssignment", {{"monitorId", "primary"}});
    EXPECT_EQ(response["result"]["kind"], "none");
}

TEST_F(UiBridgeTest, AssignSingleThenGetAssignmentRoundTrips) {
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();
    ASSERT_EQ(call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}})["result"]["id"],
              "Rainy Day");

    const json assignResponse = call(
        "assignSingle", {{"monitorId", "primary"}, {"wallpaperId", "Rainy Day"}, {"fpsCap", 30}});
    ASSERT_TRUE(assignResponse.contains("result"));
    EXPECT_EQ(host_->rebuildCount_, 1);

    const json assignment = call("getAssignment", {{"monitorId", "primary"}})["result"];
    EXPECT_EQ(assignment["kind"], "single");
    EXPECT_EQ(assignment["wallpaperId"], "Rainy Day");
    EXPECT_EQ(assignment["fpsCap"], 30);
}

TEST_F(UiBridgeTest, AssignSinglePersistsVolumeMuteAndSpeed) {
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();
    call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});

    const json response = call("assignSingle", {{"monitorId", "primary"},
                                                {"wallpaperId", "Rainy Day"},
                                                {"fpsCap", 30},
                                                {"volume", 40},
                                                {"muted", true},
                                                {"playbackSpeed", 1.5}});
    ASSERT_TRUE(response.contains("result")) << response.dump();

    ASSERT_EQ(host_->settings_.profiles.size(), 1u);
    EXPECT_EQ(host_->settings_.profiles[0].volume, 40);
    EXPECT_TRUE(host_->settings_.profiles[0].muted);
    EXPECT_DOUBLE_EQ(host_->settings_.profiles[0].playbackSpeed, 1.5);

    const json assignment = call("getAssignment", {{"monitorId", "primary"}})["result"];
    EXPECT_EQ(assignment["volume"], 40);
    EXPECT_EQ(assignment["muted"], true);
    EXPECT_DOUBLE_EQ(assignment["playbackSpeed"].get<double>(), 1.5);
}

TEST_F(UiBridgeTest, AssignSingleRemembersTheLastSavedVolumeAsTheDialogDefault) {
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();
    call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});

    call("assignSingle", {{"monitorId", "primary"},
                          {"wallpaperId", "Rainy Day"},
                          {"fpsCap", 30},
                          {"volume", 25},
                          {"muted", true}});

    const json settings = call("getSettings")["result"];
    EXPECT_EQ(settings["defaultVolume"], 25);
    EXPECT_EQ(settings["defaultMuted"], true);
}

TEST_F(UiBridgeTest, AssignSingleWithoutPlaybackFieldsFallsBackToTheRememberedDefaults) {
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();
    call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});
    host_->settings_.defaultVolume = 60;
    host_->settings_.defaultMuted = true;

    call("assignSingle", {{"monitorId", "primary"}, {"wallpaperId", "Rainy Day"}, {"fpsCap", 30}});

    ASSERT_EQ(host_->settings_.profiles.size(), 1u);
    EXPECT_EQ(host_->settings_.profiles[0].volume, 60);
    EXPECT_TRUE(host_->settings_.profiles[0].muted);
    EXPECT_DOUBLE_EQ(host_->settings_.profiles[0].playbackSpeed, 1.0);
}

TEST_F(UiBridgeTest, AssignSingleRejectsAnOutOfRangeVolume) {
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();
    call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});

    for (const json& volume : {json(-1), json(101), json(50.5), json("50")}) {
        const json response = call("assignSingle", {{"monitorId", "primary"},
                                                    {"wallpaperId", "Rainy Day"},
                                                    {"fpsCap", 30},
                                                    {"volume", volume}});
        EXPECT_TRUE(response.contains("error")) << "volume " << volume.dump();
    }
    EXPECT_TRUE(host_->settings_.profiles.empty());
    EXPECT_EQ(host_->settings_.defaultVolume, 100);
    EXPECT_EQ(host_->persistCount_, 0);
}

TEST_F(UiBridgeTest, AssignSingleRejectsAnOutOfRangePlaybackSpeed) {
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();
    call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});

    for (const json& speed : {json(0), json(-1.0), json(0.2), json(2.5), json("1")}) {
        const json response = call("assignSingle", {{"monitorId", "primary"},
                                                    {"wallpaperId", "Rainy Day"},
                                                    {"fpsCap", 30},
                                                    {"playbackSpeed", speed}});
        EXPECT_TRUE(response.contains("error")) << "speed " << speed.dump();
    }
    EXPECT_TRUE(host_->settings_.profiles.empty());
    EXPECT_EQ(host_->persistCount_, 0);
}

TEST_F(UiBridgeTest, AssignPlaylistPersistsVolumeMuteAndSpeed) {
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();
    call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});
    const json playlist{
        {"wallpaperIds", {"Rainy Day"}}, {"intervalSeconds", 60}, {"mode", "sequential"}};

    call("assignPlaylist", {{"monitorId", "primary"},
                            {"playlist", playlist},
                            {"fpsCap", 15},
                            {"volume", 10},
                            {"muted", false},
                            {"playbackSpeed", 0.5}});

    const json assignment = call("getAssignment", {{"monitorId", "primary"}})["result"];
    EXPECT_EQ(assignment["kind"], "playlist");
    EXPECT_EQ(assignment["volume"], 10);
    EXPECT_EQ(assignment["muted"], false);
    EXPECT_DOUBLE_EQ(assignment["playbackSpeed"].get<double>(), 0.5);
    EXPECT_EQ(host_->settings_.defaultVolume, 10);
}

TEST_F(UiBridgeTest, AssignPlaylistRejectsAnOutOfRangeVolume) {
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();
    call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});
    const json playlist{
        {"wallpaperIds", {"Rainy Day"}}, {"intervalSeconds", 60}, {"mode", "sequential"}};

    const json response =
        call("assignPlaylist",
             {{"monitorId", "primary"}, {"playlist", playlist}, {"fpsCap", 15}, {"volume", 200}});
    EXPECT_TRUE(response.contains("error"));
    EXPECT_TRUE(host_->settings_.profiles.empty());
}

TEST_F(UiBridgeTest, AssignSingleFailsForAnUnknownWallpaperId) {
    const json response = call(
        "assignSingle", {{"monitorId", "primary"}, {"wallpaperId", "nonexistent"}, {"fpsCap", 30}});
    EXPECT_TRUE(response.contains("error"));
    EXPECT_EQ(host_->persistCount_, 0);
    EXPECT_EQ(host_->rebuildCount_, 0);
}

TEST_F(UiBridgeTest, AssignSingleFailsForAnUnknownMonitorId) {
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();
    call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});

    const json response =
        call("assignSingle",
             {{"monitorId", "nonexistent"}, {"wallpaperId", "Rainy Day"}, {"fpsCap", 30}});
    EXPECT_TRUE(response.contains("error"));
}

TEST_F(UiBridgeTest, AssignPlaylistThenGetAssignmentRoundTrips) {
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();
    call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});
    host_->nextPickResult_ = writeSourceFile("snow.mp4", "fake video 2").string();
    call("importWallpaper", {{"title", "Snowy Day"}, {"type", "video"}});

    const json playlist = {{"wallpaperIds", {"Rainy Day", "Snowy Day"}},
                           {"intervalSeconds", 120},
                           {"mode", "shuffle"}};
    call("assignPlaylist", {{"monitorId", "primary"}, {"playlist", playlist}, {"fpsCap", 15}});

    const json assignment = call("getAssignment", {{"monitorId", "primary"}})["result"];
    EXPECT_EQ(assignment["kind"], "playlist");
    EXPECT_EQ(assignment["playlist"]["wallpaperIds"], json({"Rainy Day", "Snowy Day"}));
    EXPECT_EQ(assignment["playlist"]["intervalSeconds"], 120);
    EXPECT_EQ(assignment["playlist"]["mode"], "shuffle");
    EXPECT_EQ(assignment["fpsCap"], 15);
}

TEST_F(UiBridgeTest, ClearAssignmentResetsAMonitorBackToNone) {
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();
    call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});
    call("assignSingle", {{"monitorId", "primary"}, {"wallpaperId", "Rainy Day"}, {"fpsCap", 30}});

    call("clearAssignment", {{"monitorId", "primary"}});

    EXPECT_EQ(call("getAssignment", {{"monitorId", "primary"}})["result"]["kind"], "none");
}

TEST_F(UiBridgeTest, AssignSingleWithSyncMonitorsOnAppliesToEveryMonitor) {
    call("updateSettings", {{"syncMonitors", true}});
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();
    call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});

    call("assignSingle",
         {{"monitorId", "secondary"}, {"wallpaperId", "Rainy Day"}, {"fpsCap", 30}});

    const json primaryAssignment = call("getAssignment", {{"monitorId", "primary"}})["result"];
    const json secondaryAssignment = call("getAssignment", {{"monitorId", "secondary"}})["result"];
    EXPECT_EQ(primaryAssignment["kind"], "single");
    EXPECT_EQ(primaryAssignment["wallpaperId"], "Rainy Day");
    EXPECT_EQ(secondaryAssignment["kind"], "single");
    EXPECT_EQ(secondaryAssignment["wallpaperId"], "Rainy Day");
}

TEST_F(UiBridgeTest, AssignPlaylistWithSyncMonitorsOnAppliesToEveryMonitor) {
    call("updateSettings", {{"syncMonitors", true}});
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();
    call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});
    host_->nextPickResult_ = writeSourceFile("snow.mp4", "fake video 2").string();
    call("importWallpaper", {{"title", "Snowy Day"}, {"type", "video"}});
    const json playlist = {{"wallpaperIds", {"Rainy Day", "Snowy Day"}},
                           {"intervalSeconds", 120},
                           {"mode", "sequential"}};

    call("assignPlaylist", {{"monitorId", "secondary"}, {"playlist", playlist}, {"fpsCap", 15}});

    const json primaryAssignment = call("getAssignment", {{"monitorId", "primary"}})["result"];
    EXPECT_EQ(primaryAssignment["kind"], "playlist");
    EXPECT_EQ(primaryAssignment["playlist"]["wallpaperIds"], json({"Rainy Day", "Snowy Day"}));
}

TEST_F(UiBridgeTest, ClearAssignmentWithSyncMonitorsOnClearsEveryMonitor) {
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();
    call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});
    call("updateSettings", {{"syncMonitors", true}});
    call("assignSingle", {{"monitorId", "primary"}, {"wallpaperId", "Rainy Day"}, {"fpsCap", 30}});

    call("clearAssignment", {{"monitorId", "secondary"}});

    EXPECT_EQ(call("getAssignment", {{"monitorId", "primary"}})["result"]["kind"], "none");
    EXPECT_EQ(call("getAssignment", {{"monitorId", "secondary"}})["result"]["kind"], "none");
}

TEST_F(UiBridgeTest, AssignSingleWithSyncMonitorsOffOnlyAffectsTheNamedMonitor) {
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();
    call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});

    call("assignSingle", {{"monitorId", "primary"}, {"wallpaperId", "Rainy Day"}, {"fpsCap", 30}});

    EXPECT_EQ(call("getAssignment", {{"monitorId", "secondary"}})["result"]["kind"], "none");
}

TEST_F(UiBridgeTest, TurningOnSyncMonitorsCopiesThePrimarysCurrentAssignmentToOthers) {
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();
    call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});
    call("assignSingle", {{"monitorId", "primary"}, {"wallpaperId", "Rainy Day"}, {"fpsCap", 30}});

    call("updateSettings", {{"syncMonitors", true}});

    const json secondaryAssignment = call("getAssignment", {{"monitorId", "secondary"}})["result"];
    EXPECT_EQ(secondaryAssignment["kind"], "single");
    EXPECT_EQ(secondaryAssignment["wallpaperId"], "Rainy Day");
}

TEST_F(UiBridgeTest, TurningOnSyncMonitorsWithNoPrimaryAssignmentClearsEveryMonitor) {
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();
    call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});
    call("assignSingle",
         {{"monitorId", "secondary"}, {"wallpaperId", "Rainy Day"}, {"fpsCap", 30}});

    call("updateSettings", {{"syncMonitors", true}});

    EXPECT_EQ(call("getAssignment", {{"monitorId", "secondary"}})["result"]["kind"], "none");
}

TEST_F(UiBridgeTest, TurningOffSyncMonitorsLeavesCurrentAssignmentsAloneAndSkipsRebuild) {
    call("updateSettings", {{"syncMonitors", true}});
    const int rebuildsBeforeTurningOff = host_->rebuildCount_;

    call("updateSettings", {{"syncMonitors", false}});

    EXPECT_FALSE(host_->settings_.syncMonitors);
    EXPECT_EQ(host_->rebuildCount_, rebuildsBeforeTurningOff);
}

TEST_F(UiBridgeTest, ImportWallpaperReturnsNullWhenThePickerIsCancelled) {
    host_->nextPickResult_.clear();
    const json response = call("importWallpaper", {{"title", "Anything"}, {"type", "video"}});
    EXPECT_TRUE(response["result"].is_null());
    EXPECT_TRUE(call("getLibrary")["result"].empty());
    EXPECT_EQ(host_->generateThumbnailCallCount_, 0);
}

TEST_F(UiBridgeTest, ImportWallpaperThrowsWithTheRealReasonOnAnActualImportFailure) {
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();
    call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});

    // Same title again — a real import failure (DestinationAlreadyExists),
    // not a cancelled picker, so it must surface as a distinct error
    // rather than the same null the cancelled-picker case returns.
    host_->nextPickResult_ = writeSourceFile("rain2.mp4", "fake video 2").string();
    const json response = call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});

    ASSERT_TRUE(response.contains("error"));
    EXPECT_NE(response["error"].get<std::string>().find("Rainy Day"), std::string::npos);
}

TEST_F(UiBridgeTest, ImportWallpaperCallsGenerateThumbnailWithTheImportedContentDir) {
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();
    call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});

    EXPECT_EQ(host_->generateThumbnailCallCount_, 1);
    EXPECT_EQ(host_->lastThumbnailTitle_, "Rainy Day");
    EXPECT_EQ(host_->lastThumbnailType_, WallpaperType::Video);
    EXPECT_EQ(host_->lastThumbnailContentDir_, host_->library_.pathForTitle("Rainy Day"));
}

TEST_F(UiBridgeTest, ImportWallpaperResponseCarriesThumbnailUrlWhenGenerationSucceeds) {
    host_->generateThumbnailShouldSucceed_ = true;
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();

    const json response = call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});

    ASSERT_TRUE(response["result"].contains("thumbnailUrl"));
    EXPECT_TRUE(response["result"]["thumbnailUrl"].get<std::string>().starts_with(
        "data:image/png;base64,"));
}

TEST_F(UiBridgeTest, ImportWallpaperResponseOmitsThumbnailUrlWhenGenerationFails) {
    host_->generateThumbnailShouldSucceed_ = false;
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();

    const json response = call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});

    EXPECT_FALSE(response["result"].contains("thumbnailUrl"));
}

TEST_F(UiBridgeTest, GetLibraryCarriesThumbnailUrlForAnAlreadyGeneratedThumbnail) {
    host_->generateThumbnailShouldSucceed_ = true;
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();
    call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});

    const json library = call("getLibrary")["result"];
    ASSERT_EQ(library.size(), 1u);
    EXPECT_TRUE(
        library[0]["thumbnailUrl"].get<std::string>().starts_with("data:image/png;base64,"));
}

TEST_F(UiBridgeTest, RenameWallpaperUpdatesAnExistingSingleAssignmentsPath) {
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();
    call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});
    call("assignSingle", {{"monitorId", "primary"}, {"wallpaperId", "Rainy Day"}, {"fpsCap", 30}});

    call("renameWallpaper", {{"id", "Rainy Day"}, {"newTitle", "Stormy Day"}});

    const json assignment = call("getAssignment", {{"monitorId", "primary"}})["result"];
    EXPECT_EQ(assignment["wallpaperId"], "Stormy Day");
    // One rebuild from assignSingle above, plus another since the rename
    // changed an active assignment's path — playback needs restarting.
    EXPECT_EQ(host_->rebuildCount_, 2);
}

TEST_F(UiBridgeTest, RenamingAWallpaperNotAssignedToAnyMonitorSkipsTheRebuild) {
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();
    call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});

    call("renameWallpaper", {{"id", "Rainy Day"}, {"newTitle", "Stormy Day"}});

    EXPECT_EQ(host_->rebuildCount_, 0);
    EXPECT_GE(host_->persistCount_, 1);
}

TEST_F(UiBridgeTest, RemoveWallpaperClearsASingleAssignmentReferencingIt) {
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();
    call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});
    call("assignSingle", {{"monitorId", "primary"}, {"wallpaperId", "Rainy Day"}, {"fpsCap", 30}});

    call("removeWallpaper", {{"id", "Rainy Day"}});

    EXPECT_EQ(call("getAssignment", {{"monitorId", "primary"}})["result"]["kind"], "none");
    // One rebuild from assignSingle above, plus another for the removal
    // that cleared that assignment.
    EXPECT_EQ(host_->rebuildCount_, 2);
}

TEST_F(UiBridgeTest, RemovingAWallpaperNotAssignedToAnyMonitorSkipsTheRebuild) {
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();
    call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});

    call("removeWallpaper", {{"id", "Rainy Day"}});

    EXPECT_EQ(host_->rebuildCount_, 0);
    EXPECT_GE(host_->persistCount_, 1);
}

TEST_F(UiBridgeTest, RemoveWallpaperDropsItFromAPlaylistWithoutClearingTheWholeAssignment) {
    host_->nextPickResult_ = writeSourceFile("rain.mp4", "fake video").string();
    call("importWallpaper", {{"title", "Rainy Day"}, {"type", "video"}});
    host_->nextPickResult_ = writeSourceFile("snow.mp4", "fake video 2").string();
    call("importWallpaper", {{"title", "Snowy Day"}, {"type", "video"}});
    const json playlist = {{"wallpaperIds", {"Rainy Day", "Snowy Day"}},
                           {"intervalSeconds", 120},
                           {"mode", "sequential"}};
    call("assignPlaylist", {{"monitorId", "primary"}, {"playlist", playlist}, {"fpsCap", 15}});

    call("removeWallpaper", {{"id", "Rainy Day"}});

    const json assignment = call("getAssignment", {{"monitorId", "primary"}})["result"];
    EXPECT_EQ(assignment["kind"], "playlist");
    EXPECT_EQ(assignment["playlist"]["wallpaperIds"], json({"Snowy Day"}));
}

TEST_F(UiBridgeTest, GetSettingsReflectsHostSettings) {
    host_->settings_.pauseOnBattery = true;
    host_->settings_.pauseOnBatterySaver = true;
    host_->settings_.reducedFpsCap = 10;
    host_->settings_.pauseBelowBatteryPercent = 20;
    host_->settings_.syncLockScreen = true;
    host_->settings_.syncMonitors = true;
    host_->settings_.themeOverride = "dark";
    host_->settings_.languageOverride = "pt-BR";
    const json response = call("getSettings")["result"];
    EXPECT_EQ(response["pauseOnBattery"], true);
    EXPECT_EQ(response["pauseOnBatterySaver"], true);
    EXPECT_EQ(response["reducedFpsCap"], 10);
    EXPECT_EQ(response["pauseBelowBatteryPercent"], 20);
    EXPECT_EQ(response["syncLockScreen"], true);
    EXPECT_EQ(response["syncMonitors"], true);
    EXPECT_EQ(response["themeOverride"], "dark");
    EXPECT_EQ(response["languageOverride"], "pt-BR");
}

TEST_F(UiBridgeTest, UpdateSettingsAppliesAPartialPatch) {
    call("updateSettings", {{"pauseOnBattery", true}});
    EXPECT_TRUE(host_->settings_.pauseOnBattery);
    EXPECT_TRUE(host_->settings_.launchOnStartup);  // untouched field keeps its default
    EXPECT_EQ(host_->persistCount_, 1);
    // A settings toggle doesn't touch any monitor's assignment, so it
    // shouldn't pay for restarting playback on every monitor.
    EXPECT_EQ(host_->rebuildCount_, 0);
}

TEST_F(UiBridgeTest, UpdateSettingsAppliesBatteryThrottleFields) {
    call("updateSettings",
         {{"pauseOnBatterySaver", true}, {"reducedFpsCap", 10}, {"pauseBelowBatteryPercent", 20}});
    EXPECT_TRUE(host_->settings_.pauseOnBatterySaver);
    EXPECT_EQ(host_->settings_.reducedFpsCap, 10);
    EXPECT_EQ(host_->settings_.pauseBelowBatteryPercent, 20);
    EXPECT_EQ(host_->persistCount_, 1);
}

TEST_F(UiBridgeTest, UpdateSettingsRejectsANonPositiveReducedFpsCap) {
    const json response = call("updateSettings", {{"reducedFpsCap", 0}});
    EXPECT_TRUE(response.contains("error"));
    EXPECT_EQ(host_->settings_.reducedFpsCap, 15);  // left untouched
}

TEST_F(UiBridgeTest, UpdateSettingsRejectsAnOutOfRangePauseBelowBatteryPercent) {
    const json response = call("updateSettings", {{"pauseBelowBatteryPercent", 101}});
    EXPECT_TRUE(response.contains("error"));
    EXPECT_EQ(host_->settings_.pauseBelowBatteryPercent, -1);  // left untouched
}

TEST_F(UiBridgeTest, UpdateSettingsAcceptsNegativeOneAsADisabledPauseBelowBatteryPercent) {
    call("updateSettings", {{"pauseBelowBatteryPercent", -1}});
    EXPECT_EQ(host_->settings_.pauseBelowBatteryPercent, -1);
    EXPECT_EQ(host_->persistCount_, 1);
}

TEST_F(UiBridgeTest, UpdateSettingsAppliesSyncLockScreen) {
    call("updateSettings", {{"syncLockScreen", true}});
    EXPECT_TRUE(host_->settings_.syncLockScreen);
    EXPECT_EQ(host_->persistCount_, 1);
}

TEST_F(UiBridgeTest, GetThemeReturnsWhateverTheHostReports) {
    host_->theme_ = "light";
    EXPECT_EQ(call("getTheme")["result"], "light");
}

TEST_F(UiBridgeTest, GetThemeIgnoresThemeOverrideAndReturnsTheRawOsTheme) {
    // Deliberate: settings-ui/'s useSystemTheme.ts applies themeOverride
    // client-side, so the bridge protocol always carries the raw OS theme —
    // see ui_bridge.cpp's getTheme handler comment.
    host_->theme_ = "dark";
    host_->settings_.themeOverride = "light";
    EXPECT_EQ(call("getTheme")["result"], "dark");
}

TEST_F(UiBridgeTest, UpdateSettingsAppliesThemeOverride) {
    call("updateSettings", {{"themeOverride", "dark"}});
    EXPECT_EQ(host_->settings_.themeOverride, "dark");
    EXPECT_EQ(host_->persistCount_, 1);
    EXPECT_EQ(host_->rebuildCount_, 0);
}

TEST_F(UiBridgeTest, UpdateSettingsRejectsAnUnknownThemeOverrideValue) {
    const json response = call("updateSettings", {{"themeOverride", "sepia"}});
    EXPECT_TRUE(response.contains("error"));
    EXPECT_EQ(host_->settings_.themeOverride, "system");  // left untouched
}

TEST_F(UiBridgeTest, UpdateSettingsRejectsAnInvalidThemeOverrideBeforeMutatingOtherFields) {
    // themeOverride is validated before any field in the same patch is
    // applied to the live Settings& — otherwise an earlier field (here,
    // pauseOnBattery) would be mutated in memory and then left
    // unpersisted once the throw skips persistSettings().
    const json response =
        call("updateSettings", {{"pauseOnBattery", true}, {"themeOverride", "sepia"}});
    EXPECT_TRUE(response.contains("error"));
    EXPECT_FALSE(host_->settings_.pauseOnBattery);
    EXPECT_EQ(host_->persistCount_, 0);
}

TEST(UiBridgeResolveTheme, ReturnsTheOverrideWheneverItIsNotSystem) {
    EXPECT_EQ(UiBridge::resolveTheme("dark", "light"), "dark");
    EXPECT_EQ(UiBridge::resolveTheme("light", "dark"), "light");
}

TEST(UiBridgeResolveTheme, FallsBackToTheOsThemeWhenOverrideIsSystem) {
    EXPECT_EQ(UiBridge::resolveTheme("system", "light"), "light");
    EXPECT_EQ(UiBridge::resolveTheme("system", "dark"), "dark");
}

TEST_F(UiBridgeTest, GetLanguageReturnsWhateverTheHostReports) {
    host_->language_ = "fr";
    EXPECT_EQ(call("getLanguage")["result"], "fr");
}

TEST_F(UiBridgeTest, GetLanguageIgnoresLanguageOverrideAndReturnsTheRawOsLanguage) {
    host_->language_ = "ru";
    host_->settings_.languageOverride = "es";
    EXPECT_EQ(call("getLanguage")["result"], "ru");
}

TEST_F(UiBridgeTest, UpdateSettingsAppliesLanguageOverride) {
    call("updateSettings", {{"languageOverride", "zh-CN"}});
    EXPECT_EQ(host_->settings_.languageOverride, "zh-CN");
    EXPECT_EQ(host_->persistCount_, 1);
    EXPECT_EQ(host_->rebuildCount_, 0);
}

TEST_F(UiBridgeTest, UpdateSettingsRejectsAnUnknownLanguageOverrideValue) {
    const json response = call("updateSettings", {{"languageOverride", "klingon"}});
    EXPECT_TRUE(response.contains("error"));
    EXPECT_EQ(host_->settings_.languageOverride, "system");  // left untouched
}

TEST_F(UiBridgeTest, UpdateSettingsRejectsAnInvalidLanguageOverrideBeforeMutatingOtherFields) {
    const json response =
        call("updateSettings", {{"pauseOnBattery", true}, {"languageOverride", "klingon"}});
    EXPECT_TRUE(response.contains("error"));
    EXPECT_FALSE(host_->settings_.pauseOnBattery);
    EXPECT_EQ(host_->persistCount_, 0);
}

TEST(UiBridgeResolveLanguage, ReturnsTheOverrideWheneverItIsNotSystem) {
    EXPECT_EQ(UiBridge::resolveLanguage("pt-BR", "en"), "pt-BR");
    EXPECT_EQ(UiBridge::resolveLanguage("en", "pt-BR"), "en");
}

TEST(UiBridgeResolveLanguage, FallsBackToTheOsLanguageWhenOverrideIsSystem) {
    EXPECT_EQ(UiBridge::resolveLanguage("system", "fr"), "fr");
    EXPECT_EQ(UiBridge::resolveLanguage("system", "ru"), "ru");
}

TEST_F(UiBridgeTest, UnknownMethodReturnsAnError) {
    const json response = call("bogusMethod");
    EXPECT_TRUE(response.contains("error"));
}

TEST_F(UiBridgeTest, GetAppVersionReturnsWhateverTheHostReports) {
    host_->version_ = "0.3.1";
    EXPECT_EQ(call("getAppVersion")["result"], "0.3.1");
}

TEST_F(UiBridgeTest, CheckForUpdateReportsNoUpdateAvailable) {
    host_->nextUpdateCheckResult_ = UpdateCheckResult{
        .checkSucceeded = true, .updateAvailable = false, .latestVersion = "0.1.0"};
    const json result = call("checkForUpdate")["result"];
    EXPECT_EQ(result["checkSucceeded"], true);
    EXPECT_EQ(result["updateAvailable"], false);
    EXPECT_EQ(result["latestVersion"], "0.1.0");
}

TEST_F(UiBridgeTest, CheckForUpdateReportsAnAvailableUpdate) {
    host_->nextUpdateCheckResult_ =
        UpdateCheckResult{.checkSucceeded = true,
                          .updateAvailable = true,
                          .latestVersion = "0.2.0",
                          .downloadUrl = "https://example.com/UmbraSetup-0.2.0.exe"};
    const json result = call("checkForUpdate")["result"];
    EXPECT_EQ(result["updateAvailable"], true);
    EXPECT_EQ(result["latestVersion"], "0.2.0");
    EXPECT_EQ(result["downloadUrl"], "https://example.com/UmbraSetup-0.2.0.exe");
}

TEST_F(UiBridgeTest, CheckForUpdateSurfacesAFailedCheck) {
    host_->nextUpdateCheckResult_ =
        UpdateCheckResult{.checkSucceeded = false, .error = "network unreachable"};
    const json result = call("checkForUpdate")["result"];
    EXPECT_EQ(result["checkSucceeded"], false);
    EXPECT_EQ(result["error"], "network unreachable");
}

TEST_F(UiBridgeTest, ApplyUpdatePassesTheDownloadUrlToTheHost) {
    const json response =
        call("applyUpdate", {{"downloadUrl", "https://example.com/UmbraSetup-0.2.0.exe"}});
    EXPECT_EQ(response["result"], true);
    EXPECT_EQ(host_->lastApplyUpdateDownloadUrl_, "https://example.com/UmbraSetup-0.2.0.exe");
    EXPECT_EQ(host_->applyUpdateCallCount_, 1);
}

TEST_F(UiBridgeTest, ApplyUpdateReportsFailureFromTheHost) {
    host_->applyUpdateShouldSucceed_ = false;
    const json response =
        call("applyUpdate", {{"downloadUrl", "https://example.com/UmbraSetup-0.2.0.exe"}});
    EXPECT_EQ(response["result"], false);
}

TEST(UiBridgeThemeEvent, BuildsTheExpectedEventEnvelope) {
    const json event = json::parse(UiBridge::buildThemeChangedEvent("dark"));
    EXPECT_EQ(event["event"], "themeChanged");
    EXPECT_EQ(event["payload"], "dark");
}

TEST_F(UiBridgeTest, StartUrlImportStartsTheDownload) {
    const json response =
        call("startUrlImport", {{"title", "Clip"}, {"url", "https://youtu.be/abc"}});
    EXPECT_FALSE(response.contains("error")) << response.dump();
    ASSERT_EQ(host_->startedUrls_.size(), 1u);
    EXPECT_EQ(host_->startedUrls_[0], "https://youtu.be/abc");
}

TEST_F(UiBridgeTest, StartUrlImportRejectsATakenTitleBeforeDownloading) {
    ASSERT_TRUE(host_->library_.import("Clip", writeSourceFile("a.mp4", "bytes")).success);
    const json response =
        call("startUrlImport", {{"title", "Clip"}, {"url", "https://youtu.be/abc"}});
    EXPECT_TRUE(response.contains("error"));
    EXPECT_TRUE(host_->startedUrls_.empty());
}

TEST_F(UiBridgeTest, StartUrlImportRejectsANonHttpLink) {
    const json response =
        call("startUrlImport", {{"title", "Clip"}, {"url", "file:///C:/Windows/win.ini"}});
    EXPECT_TRUE(response.contains("error"));
    EXPECT_TRUE(host_->startedUrls_.empty());
}

TEST_F(UiBridgeTest, StartUrlImportRefusesASecondConcurrentDownload) {
    call("startUrlImport", {{"title", "One"}, {"url", "https://youtu.be/a"}});
    const json response = call("startUrlImport", {{"title", "Two"}, {"url", "https://youtu.be/b"}});
    EXPECT_TRUE(response.contains("error"));
    EXPECT_EQ(host_->startedUrls_.size(), 1u);
}

TEST_F(UiBridgeTest, UrlImportStatusReportsProgress) {
    call("startUrlImport", {{"title", "Clip"}, {"url", "https://youtu.be/abc"}});
    host_->download_.fraction = 0.25;
    const json status = call("getUrlImportStatus")["result"];
    EXPECT_EQ(status["phase"], "downloading");
    EXPECT_DOUBLE_EQ(status["fraction"].get<double>(), 0.25);

    host_->download_.phase = umbra::DownloadPhase::PreparingTools;
    host_->download_.fraction.reset();
    const json preparing = call("getUrlImportStatus")["result"];
    EXPECT_EQ(preparing["phase"], "preparing");
    EXPECT_TRUE(preparing["fraction"].is_null());
}

TEST_F(UiBridgeTest, AFinishedDownloadIsImportedUnderTheRequestedTitle) {
    call("startUrlImport", {{"title", "Clip"}, {"url", "https://youtu.be/abc"}});
    host_->download_.phase = umbra::DownloadPhase::Finished;
    host_->download_.file = writeSourceFile("media.mp4", "downloaded bytes");
    const int discardsBefore = host_->discardCount_;

    const json status = call("getUrlImportStatus")["result"];
    EXPECT_EQ(status["phase"], "done");
    EXPECT_EQ(status["item"]["title"], "Clip");
    EXPECT_EQ(status["item"]["type"], "video");
    EXPECT_TRUE(fs::exists(host_->library_.pathForTitle("Clip") / "video.mp4"));
    EXPECT_EQ(host_->generateThumbnailCallCount_, 1);
    // The temporary download is discarded, and reported only once.
    EXPECT_EQ(host_->discardCount_, discardsBefore + 1);
    EXPECT_EQ(call("getUrlImportStatus")["result"]["phase"], "idle");
}

TEST_F(UiBridgeTest, AFailedDownloadReportsItsErrorCodeAndDetail) {
    call("startUrlImport", {{"title", "Clip"}, {"url", "https://youtu.be/abc"}});
    host_->download_.phase = umbra::DownloadPhase::Failed;
    host_->download_.error = umbra::DownloadError::SiteFailed;
    host_->download_.errorDetail = "Video unavailable";
    const int discardsBefore = host_->discardCount_;

    const json status = call("getUrlImportStatus")["result"];
    EXPECT_EQ(status["phase"], "failed");
    EXPECT_EQ(status["error"], "siteFailed");
    EXPECT_EQ(status["detail"], "Video unavailable");
    EXPECT_FALSE(fs::exists(host_->library_.pathForTitle("Clip")));
    EXPECT_EQ(host_->discardCount_, discardsBefore + 1);
}

TEST_F(UiBridgeTest, CancelUrlImportCancelsTheDownload) {
    call("startUrlImport", {{"title", "Clip"}, {"url", "https://youtu.be/abc"}});
    call("cancelUrlImport");
    EXPECT_EQ(host_->cancelCount_, 1);

    host_->download_.phase = umbra::DownloadPhase::Cancelled;
    EXPECT_EQ(call("getUrlImportStatus")["result"]["phase"], "cancelled");
    EXPECT_EQ(call("getUrlImportStatus")["result"]["phase"], "idle");
}

TEST_F(UiBridgeTest, AnUncollectedEndedDownloadDoesntBlockTheNextOne) {
    call("startUrlImport", {{"title", "One"}, {"url", "https://youtu.be/a"}});
    host_->download_.phase = umbra::DownloadPhase::Failed;
    const json response = call("startUrlImport", {{"title", "Two"}, {"url", "https://youtu.be/b"}});
    EXPECT_FALSE(response.contains("error")) << response.dump();
    EXPECT_EQ(host_->startedUrls_.size(), 2u);
}
