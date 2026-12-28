#pragma once
// Latest-release lookup that stays clear of GitHub's API limit.
//
// api.github.com allows 60 requests per hour and IP address without a login,
// and on mobile networks many people share one address. Answers are therefore
// cached (memory and disk), and when the API refuses, the same facts are read
// from the public release page, which that limit does not cover.
#include <cstdint>
#include <ctime>
#include <functional>
#include <map>
#include <mutex>
#include <string>

namespace GithubReleases {

using GetFn = std::function<bool(const std::string &url, std::string &body,
                                 size_t maxBytes, std::string &err)>;

// Pure helpers, see tests/github_releases_test.cpp.
std::string tagFromReleasePage(const std::string &html);
// Builds the part of the API answer the app uses: tag_name and assets with
// name, browser_download_url and digest. Empty when no asset was found.
std::string jsonFromAssetsPage(const std::string &repo, const std::string &tag,
                               const std::string &html);

class Client {
public:
  // `cacheDir` may be empty for a memory-only cache.
  Client(GetFn get, std::string cacheDir, std::function<time_t()> now)
      : get_(std::move(get)), dir_(std::move(cacheDir)), now_(std::move(now)) {}

  // JSON of the latest release of "owner/name". An answer younger than
  // `maxAge` seconds is reused; an older one is still returned when GitHub
  // cannot be reached.
  bool latest(const std::string &repo, int maxAge, std::string &json,
              std::string &err);

private:
  struct Entry {
    std::string json; // empty: the repository has no published release
    time_t at = 0;
  };
  bool fetch(const std::string &repo, std::string &json, std::string &err);
  bool fetchFromPage(const std::string &repo, std::string &json,
                     std::string &err);
  std::string cacheFile(const std::string &repo) const;
  void load(const std::string &repo);

  GetFn get_;
  std::string dir_;
  std::function<time_t()> now_;
  std::mutex mutex_; // guards the fields below, never held during a request
  std::map<std::string, Entry> cache_;
  time_t apiBlockedUntil_ = 0;
};

// The app-wide instance.
bool latest(const std::string &repo, int maxAge, std::string &json,
            std::string &err);

} // namespace GithubReleases
