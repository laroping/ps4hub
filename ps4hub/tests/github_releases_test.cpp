// Host test for the release lookup: cache, API limit, page fallback.
// Optional arguments: <owner/name> <release page html> <assets page html>
#include "../src/github_releases.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

#define CHECK(x)                                                               \
  do {                                                                         \
    if (!(x)) {                                                                \
      std::printf("FAIL line %d: %s\n", __LINE__, #x);                         \
      std::exit(1);                                                            \
    }                                                                          \
  } while (0)

using GithubReleases::Client;

static std::string slurp(const char *p) {
  std::ifstream f(p, std::ios::binary);
  std::stringstream s;
  s << f.rdbuf();
  return s.str();
}

int main(int argc, char **argv) {
  const std::string sha(64, 'a');
  const std::string page =
      "<title>Release 1 &middot; o/r</title><include-fragment "
      "src=\"https://github.com/o/r/releases/expanded_assets/v1.0%2B2\">";
  const std::string assets =
      "<a href=\"/o/r/releases/download/v1.0%2B2/a%20b.pkg\">x</a>sha256:" + sha +
      "<a href=\"/o/r/releases/download/v1.0%2B2/c.zip\">y</a>";
  const std::string api = "{\"tag_name\":\"v9\",\"assets\":[]}";

  CHECK(GithubReleases::tagFromReleasePage(page) == "v1.0+2");
  CHECK(GithubReleases::tagFromReleasePage("<title>Releases · o/r</title>"
        "/releases/expanded_assets/beta\"").empty());
  const std::string parsed = GithubReleases::jsonFromAssetsPage("o/r", "v1", assets);
  CHECK(parsed ==
        "{\"tag_name\":\"v1\",\"assets\":[{\"name\":\"a b.pkg\","
        "\"browser_download_url\":\"https://github.com/o/r/releases/download/"
        "v1.0%2B2/a%20b.pkg\",\"digest\":\"sha256:" + sha + "\"},"
        "{\"name\":\"c.zip\",\"browser_download_url\":\"https://github.com/o/r/"
        "releases/download/v1.0%2B2/c.zip\"}]}");
  CHECK(GithubReleases::jsonFromAssetsPage("x/y", "v1", assets).empty());

  const auto dir = std::filesystem::temp_directory_path() / "ps4hub_gh_test";
  std::filesystem::remove_all(dir);
  std::filesystem::create_directories(dir);
  time_t now = 1000000;
  std::string apiError, pageError;
  int apiCalls = 0, pageCalls = 0;
  auto get = [&](const std::string &url, std::string &body, size_t,
                 std::string &err) {
    const bool isApi = url.rfind("https://api.github.com/", 0) == 0;
    ++(isApi ? apiCalls : pageCalls);
    const std::string &e = isApi ? apiError : pageError;
    if (!e.empty()) {
      err = e;
      return false;
    }
    body = isApi ? api + "\n"
                 : url.find("expanded_assets") == std::string::npos ? page : assets;
    return true;
  };
  auto clock = [&] { return now; };
  std::string json, err;
  {
    Client c(get, dir.string(), clock);
    CHECK(c.latest("o/r", 600, json, err) && json == api && apiCalls == 1);
    now += 599;
    CHECK(c.latest("o/r", 600, json, err) && apiCalls == 1); // cached
    now += 2;
    CHECK(c.latest("o/r", 600, json, err) && apiCalls == 2); // expired
  }
  Client c(get, dir.string(), clock); // app restarted
  CHECK(c.latest("o/r", 600, json, err) && json == api && apiCalls == 2);

  // API limit: the page answers, and the API is left alone for an hour.
  apiError = "GitHub answered HTTP 403";
  now += 700;
  CHECK(c.latest("o/r", 600, json, err));
  CHECK(json.find("v1.0+2") != std::string::npos && apiCalls == 3 && pageCalls == 2);
  now += 700;
  CHECK(c.latest("o/r", 600, json, err) && apiCalls == 3 && pageCalls == 4);
  now += 3600;
  apiError.clear();
  CHECK(c.latest("o/r", 600, json, err) && json == api && apiCalls == 4);

  // Offline: the older answer is used and the page is not tried.
  apiError = "network request failed";
  now += 700;
  CHECK(c.latest("o/r", 600, json, err) && json == api && pageCalls == 4);
  CHECK(!c.latest("o/other", 600, json, err) && err == apiError);
  // A clock set back does not freeze the cache.
  now -= 500000;
  apiError.clear();
  const int before = apiCalls;
  CHECK(c.latest("o/r", 600, json, err) && apiCalls == before + 1);

  // A repository without a release is remembered as such.
  apiError = "GitHub answered HTTP 404";
  const int calls = apiCalls;
  CHECK(!c.latest("o/none", 600, json, err) && err == "no published release");
  err.clear();
  CHECK(!c.latest("o/none", 600, json, err) && err == "no published release");
  CHECK(apiCalls == calls + 1);

  // A cut-off cache file is ignored.
  std::ofstream(dir / "github_o_cut.json") << "99999999\n{\"tag";
  apiError.clear();
  CHECK(c.latest("o/cut", 1 << 30, json, err) && json == api);

  if (argc == 4) {
    const std::string tag = GithubReleases::tagFromReleasePage(slurp(argv[2]));
    std::printf("live: %s\n%s\n", tag.c_str(),
                GithubReleases::jsonFromAssetsPage(argv[1], tag, slurp(argv[3])).c_str());
  }
  std::filesystem::remove_all(dir);
  std::puts("github_releases: PASS");
}
