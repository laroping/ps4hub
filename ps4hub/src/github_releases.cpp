#include "github_releases.h"

#include <cstdio>
#include <cstdlib>

namespace {

constexpr size_t kMaxJson = 1u << 20;
constexpr size_t kMaxPage = 4u << 20;
constexpr int kApiPause = 3600; // the limit is counted per hour
const char *const kNoRelease = "no published release";

bool has(const std::string &s, const char *what) {
  return s.find(what) != std::string::npos;
}

std::string upTo(const std::string &s, size_t from, const char *stops) {
  size_t end = s.find_first_of(stops, from);
  return end == std::string::npos ? std::string() : s.substr(from, end - from);
}

std::string htmlDecode(std::string s) {
  static const char *const kPairs[][2] = {
      {"&quot;", "\""}, {"&#39;", "'"}, {"&lt;", "<"}, {"&gt;", ">"},
      {"&amp;", "&"}};
  for (auto &p : kPairs)
    for (size_t i = 0; (i = s.find(p[0], i)) != std::string::npos; ++i)
      s.replace(i, std::string(p[0]).size(), p[1]);
  return s;
}

std::string urlDecode(const std::string &s) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '%' && i + 2 < s.size()) {
      char hex[3] = {s[i + 1], s[i + 2], 0};
      char *end = nullptr;
      long v = std::strtol(hex, &end, 16);
      if (end == hex + 2) {
        out += (char)v;
        i += 2;
        continue;
      }
    }
    out += s[i];
  }
  return out;
}

std::string quoted(const std::string &s) {
  std::string out = "\"";
  for (char c : s) {
    if (c == '"' || c == '\\')
      out += '\\';
    if ((unsigned char)c >= 0x20)
      out += c;
  }
  return out + "\"";
}

} // namespace

namespace GithubReleases {

std::string tagFromReleasePage(const std::string &html) {
  // Repositories with pre-releases only end up on the release list instead of
  // a release page. The API reports those as "no release", so do the same.
  if (!has(html, "<title>Release "))
    return "";
  static const std::string kMark = "/releases/expanded_assets/";
  size_t p = html.find(kMark);
  return p == std::string::npos
             ? std::string()
             : urlDecode(htmlDecode(upTo(html, p + kMark.size(), "\"'?")));
}

std::string jsonFromAssetsPage(const std::string &repo, const std::string &tag,
                               const std::string &html) {
  const std::string mark = "href=\"/" + repo + "/releases/download/";
  std::string assets;
  size_t p = html.find(mark);
  while (p != std::string::npos) {
    const size_t next = html.find(mark, p + mark.size());
    const std::string path = htmlDecode(upTo(html, p + 6, "\""));
    const size_t slash = path.rfind('/');
    if (slash != std::string::npos && slash + 1 < path.size()) {
      if (!assets.empty())
        assets += ",";
      assets += "{\"name\":" + quoted(urlDecode(path.substr(slash + 1))) +
                ",\"browser_download_url\":" +
                quoted("https://github.com" + path);
      const size_t sha = html.find("sha256:", p);
      if (sha != std::string::npos && (next == std::string::npos || sha < next)) {
        const std::string hex = html.substr(sha + 7, 64);
        if (hex.size() == 64 &&
            hex.find_first_not_of("0123456789abcdef") == std::string::npos)
          assets += ",\"digest\":\"sha256:" + hex + "\"";
      }
      assets += "}";
    }
    p = next;
  }
  if (assets.empty())
    return "";
  return "{\"tag_name\":" + quoted(tag) + ",\"assets\":[" + assets + "]}";
}

std::string Client::cacheFile(const std::string &repo) const {
  std::string name = repo;
  for (char &c : name)
    if (c == '/')
      c = '_';
  return dir_ + "/github_" + name + ".json";
}

// File layout: fetch time on the first line, then the JSON.
void Client::load(const std::string &repo) {
  if (dir_.empty() || cache_.count(repo))
    return;
  FILE *f = std::fopen(cacheFile(repo).c_str(), "rb");
  if (!f)
    return;
  std::string data;
  char buf[4096];
  size_t n;
  while (data.size() < kMaxJson && (n = std::fread(buf, 1, sizeof(buf), f)) > 0)
    data.append(buf, n);
  std::fclose(f);
  const size_t nl = data.find('\n');
  if (nl == std::string::npos || nl + 1 >= data.size() ||
      data[nl + 1] != '{' || data.back() != '}')
    return; // damaged or cut off
  Entry e;
  e.at = (time_t)std::strtoll(data.c_str(), nullptr, 10);
  e.json = data.substr(nl + 1);
  cache_[repo] = e;
}

bool Client::fetchFromPage(const std::string &repo, std::string &json,
                           std::string &err) {
  const std::string base = "https://github.com/" + repo + "/releases/";
  std::string html;
  if (!get_(base + "latest", html, kMaxPage, err))
    return false;
  const std::string tag = tagFromReleasePage(html);
  if (tag.empty()) {
    err = kNoRelease;
    return false;
  }
  if (!get_(base + "expanded_assets/" + tag, html, kMaxPage, err))
    return false;
  json = jsonFromAssetsPage(repo, tag, html);
  if (json.empty())
    err = "no files in release " + tag;
  return !json.empty();
}

bool Client::fetch(const std::string &repo, std::string &json,
                   std::string &err) {
  bool blocked;
  {
    std::lock_guard<std::mutex> lk(mutex_);
    const time_t left = apiBlockedUntil_ - now_();
    blocked = left > 0 && left <= kApiPause; // more: the clock was set back
  }
  if (!blocked) {
    if (get_("https://api.github.com/repos/" + repo + "/releases/latest", json,
             kMaxJson, err)) {
      while (!json.empty() && (unsigned char)json.back() <= ' ')
        json.pop_back();
      return true;
    }
    if (has(err, "HTTP 404")) {
      err = kNoRelease;
      return false;
    }
    if (!has(err, "HTTP "))
      return false; // no connection: the page would fail the same way
    if (has(err, "HTTP 403") || has(err, "HTTP 429")) {
      std::lock_guard<std::mutex> lk(mutex_);
      apiBlockedUntil_ = now_() + kApiPause;
    }
  }
  return fetchFromPage(repo, json, err);
}

bool Client::latest(const std::string &repo, int maxAge, std::string &json,
                    std::string &err) {
  {
    std::lock_guard<std::mutex> lk(mutex_);
    load(repo);
    auto it = cache_.find(repo);
    // A clock that was set back must not keep an entry fresh forever.
    if (it != cache_.end() && now_() >= it->second.at &&
        now_() - it->second.at < maxAge) {
      json = it->second.json;
      if (json.empty())
        err = kNoRelease;
      return !json.empty();
    }
  }

  std::string fresh;
  const bool ok = fetch(repo, fresh, err);
  std::lock_guard<std::mutex> lk(mutex_);
  if (!ok && err != kNoRelease) {
    auto it = cache_.find(repo);
    if (it == cache_.end() || it->second.json.empty())
      return false;
    json = it->second.json; // better an older answer than none
    return true;
  }
  Entry &e = cache_[repo];
  e.json = ok ? fresh : std::string();
  e.at = now_();
  if (!dir_.empty()) {
    const std::string path = cacheFile(repo);
    if (!ok) {
      std::remove(path.c_str());
    } else if (FILE *f = std::fopen(path.c_str(), "wb")) {
      const std::string data = std::to_string((long long)e.at) + "\n" + e.json;
      const bool written = std::fwrite(data.data(), 1, data.size(), f) == data.size();
      if (std::fclose(f) != 0 || !written)
        std::remove(path.c_str());
    }
  }
  json = e.json;
  return ok;
}

} // namespace GithubReleases
