#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

struct ExtHttpRequest {
    std::string method = "GET";
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
    int timeoutMs = 20000;
};

struct ExtHttpResponse {
    int status = 0;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
    std::vector<uint8_t> rawBytes;
    std::string error;

    bool ok() const { return error.empty() && status >= 200 && status < 400; }
};

using ExtHttpCallback = std::function<ExtHttpResponse(const ExtHttpRequest&)>;

struct ExtensionInfo {
    std::string id;
    std::string displayName;
    std::string version;
    std::string description;
    std::string author;
    std::string type;
    std::string iconPath;
    std::string sourceUrl;
    std::string dirPath;
    bool enabled = true;
    bool hasSearch = false;
    bool hasDownload = false;
    bool hasLyrics = false;
};

struct ExtTrack {
    std::string id;
    std::string title;
    std::string artist;
    std::string album;
    std::string durationText;
    int durationSec = 0;
    std::string coverUrl;
    std::string sourceExtId;
    std::string externalUrl;
};

struct ExtDownloadResult {
    bool ok = false;
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string mimeType;
    std::string quality;
    std::string error;
};

struct ExtLyricsResult {
    bool ok = false;
    std::string syncedLrc;
    std::string plainText;
    std::string error;
};

struct ExtImportResult {
    bool ok = false;
    std::vector<ExtensionInfo> imported;
    std::string error;
};

class ExtensionHost {
public:
    explicit ExtensionHost(std::string storageRoot = {});
    ~ExtensionHost() = default;

    void setStorageRoot(std::string storageRoot);
    const std::string& storageRoot() const { return storageRoot_; }

    void setHttpCallback(ExtHttpCallback cb);
    void setYouTubeCookie(std::string cookie);
    std::string youtubeCookie() const;

    std::vector<ExtensionInfo> listExtensions() const;
    bool setEnabled(const std::string& extId, bool enabled);
    bool removeExtension(const std::string& extId);

    // Import .spotiflac-ext (ZIP) from disk path or raw bytes
    ExtImportResult importArchiveFile(const std::string& filePath,
                                      const std::string& sourceUrl = {});
    ExtImportResult importArchiveBytes(const std::vector<uint8_t>& zipBytes,
                                       const std::string& fallbackName,
                                       const std::string& sourceUrl = {});

    // Import extension or registry from a GitHub repo / URL (supports:
    // - direct .spotiflac-ext / .zip URL (incl. GitHub blob/release URL)
    // - registry.json URL or GitHub repo containing registry.json
    // - GitHub repo containing .spotiflac-ext or manifest.json + index.js
    // - GitHub latest release .spotiflac-ext asset)
    ExtImportResult importFromGitHub(const std::string& repoOrUrl);

    std::vector<ExtTrack> searchAll(const std::string& query,
                                    std::string* errorOut = nullptr) const;
    std::vector<ExtTrack> search(const std::string& extId,
                                 const std::string& query,
                                 std::string* errorOut = nullptr) const;
    std::vector<ExtTrack> searchYouTubeMusicDirect(const std::string& query,
                                                   std::string* errorOut = nullptr) const;

    ExtDownloadResult resolveDownload(const std::string& extId,
                                      const ExtTrack& track) const;

    ExtLyricsResult fetchLyrics(const std::string& extId,
                                const std::string& title,
                                const std::string& artist,
                                const std::string& trackId = {}) const;

    bool handleUrl(const std::string& url,
                   ExtTrack* trackOut = nullptr,
                   ExtDownloadResult* downloadOut = nullptr) const;

private:
    ExtHttpResponse performHttp(const ExtHttpRequest& req) const;
    ExtDownloadResult resolveYouTubeMusicDirect(const std::string& videoId) const;

    ExtImportResult installUnpacked(const std::string& manifestJson,
                                    const std::string& indexJs,
                                    const std::vector<uint8_t>& iconBytes,
                                    const std::string& iconExt,
                                    const std::string& fallbackName,
                                    const std::string& sourceUrl);

    bool loadExtensionInfo(const std::string& dirPath, ExtensionInfo& out) const;
    bool runExtensionMethod(const ExtensionInfo& ext,
                            const std::string& action,
                            const std::string& argsJson,
                            std::string& resultJsonOut,
                            std::string& errorOut) const;

    std::string storageRoot_;
    std::string ytCookie_;
    ExtHttpCallback httpCb_;
    mutable std::mutex mutex_;
};
