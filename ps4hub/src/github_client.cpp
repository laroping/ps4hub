// Binds GithubReleases::Client to the console's HTTPS stack and data folder.
#include <sys/stat.h>

#include "config.h"
#include "gh_plugins.h"
#include "github_releases.h"

namespace GithubReleases {

bool latest(const std::string &repo, int maxAge, std::string &json,
            std::string &err) {
  static Client client(
      [](const std::string &url, std::string &body, size_t maxBytes,
         std::string &e) { return GhPlugins::httpsGet(url, body, maxBytes, e); },
      APP_WORK_DIR, [] { return std::time(nullptr); });
  mkdir(APP_WORK_DIR, 0777);
  return client.latest(repo, maxAge, json, err);
}

} // namespace GithubReleases
