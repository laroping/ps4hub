//! Self-update from GitHub Releases.
//!
//! The repository publishes PS4Hub and this app in one release, so the tag is
//! the PS4Hub version. Ours is read from "Package Sender vX.Y.Z" in the
//! release title (or notes). A download is only used when its size and SHA-256
//! match what GitHub reports for the asset.
//!
//! The API allows 60 requests per hour and IP address, which many users share
//! on mobile networks. When it refuses, the public release page is read.
//!
//! Windows lets a running exe be renamed but not overwritten: the running file
//! becomes `<exe>.old`, the new one takes its place and is used from the next
//! start on. `cleanup` removes the old file then.

use serde::Serialize;
use serde_json::Value;
use sha2::{Digest, Sha256};
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::time::Duration;

const API: &str = "https://api.github.com/repos/laroping/ps4hub/releases?per_page=10";
const WEB: &str = "https://github.com/laroping/ps4hub/releases";
const DOWNLOADS: &str = "https://github.com/laroping/ps4hub/releases/download/";
const ASSET: &str = "ps4-ps5-package-sender.exe";
const MAX_SIZE: u64 = 200 * 1024 * 1024;

#[derive(Serialize, Clone, Debug, Default, PartialEq)]
pub struct UpdateStatus {
    /// "", "checking", "downloading", "latest", "ready" or "error"
    pub state: String,
    pub version: String,
    pub percent: u32,
    pub error: String,
}

#[derive(Clone, Debug, PartialEq)]
pub struct Release {
    pub version: String,
    pub url: String,
    /// 0 when unknown (the release page only shows a rounded size)
    pub size: u64,
    pub sha256: String,
}

/// Debug builds only update against a test server given in PKGSENDER_UPDATE_API.
pub fn api_url() -> Option<String> {
    if cfg!(debug_assertions) {
        std::env::var("PKGSENDER_UPDATE_API").ok()
    } else {
        Some(API.into())
    }
}

fn parts(v: &str) -> Vec<u32> {
    let mut p: Vec<u32> = v.split('.').map(|x| x.parse().unwrap_or(0)).collect();
    while p.last() == Some(&0) {
        p.pop();
    }
    p
}

pub fn is_newer(candidate: &str, current: &str) -> bool {
    parts(candidate) > parts(current)
}

fn sender_version(text: &str) -> Option<String> {
    const MARK: &str = "Package Sender v";
    let rest = &text[text.find(MARK)? + MARK.len()..];
    let end = rest
        .find(|c: char| !c.is_ascii_digit() && c != '.')
        .unwrap_or(rest.len());
    let v = rest[..end].trim_end_matches('.');
    (!v.is_empty()).then(|| v.to_string())
}

/// Newest published release that carries this app.
pub fn newest(releases: &Value) -> Option<Release> {
    let mut best: Option<Release> = None;
    for r in releases.as_array()? {
        if r["draft"].as_bool() == Some(true) || r["prerelease"].as_bool() == Some(true) {
            continue;
        }
        let Some(version) = [&r["name"], &r["body"]]
            .into_iter()
            .find_map(|t| sender_version(t.as_str()?))
        else {
            continue;
        };
        let Some(asset) = r["assets"]
            .as_array()
            .and_then(|a| a.iter().find(|a| a["name"].as_str() == Some(ASSET)))
        else {
            continue;
        };
        let (Some(url), Some(size), Some(sha256)) = (
            asset["browser_download_url"].as_str(),
            asset["size"].as_u64(),
            asset["digest"]
                .as_str()
                .and_then(|d| d.strip_prefix("sha256:")),
        ) else {
            continue;
        };
        if best
            .as_ref()
            .is_none_or(|b| is_newer(&version, &b.version))
        {
            best = Some(Release {
                version,
                url: url.into(),
                size,
                sha256: sha256.to_ascii_lowercase(),
            });
        }
    }
    best
}

fn agent() -> ureq::Agent {
    use ureq::tls::{RootCerts, TlsConfig, TlsProvider};
    ureq::Agent::config_builder()
        .tls_config(
            TlsConfig::builder()
                .provider(TlsProvider::NativeTls)
                .root_certs(RootCerts::PlatformVerifier)
                .build(),
        )
        .user_agent("PS4PS5PackageSender")
        .timeout_connect(Some(Duration::from_secs(15)))
        .timeout_recv_response(Some(Duration::from_secs(30)))
        .timeout_global(Some(Duration::from_secs(30 * 60)))
        .build()
        .into()
}

fn get_text(url: &str) -> Result<String, String> {
    agent()
        .get(url)
        .call()
        .map_err(|e| format!("cannot reach GitHub: {e}"))?
        .body_mut()
        .read_to_string()
        .map_err(|e| format!("cannot read the release list: {e}"))
}

fn between<'a>(text: &'a str, start: &str, end: &str) -> Option<&'a str> {
    let rest = &text[text.find(start)? + start.len()..];
    Some(&rest[..rest.find(end)?])
}

/// Our exe in the asset list of a release page.
fn page_release(version: String, assets: &str) -> Option<Release> {
    let prefix = DOWNLOADS.strip_prefix("https://github.com")?;
    let mut links = assets.split("href=\"").skip(1);
    let (path, block) = links.find_map(|block| {
        let path = &block[..block.find('"')?];
        (path.starts_with(prefix) && path.rsplit('/').next() == Some(ASSET))
            .then_some((path, block))
    })?;
    let sha = block.split("sha256:").nth(1)?.get(..64)?;
    sha.chars()
        .all(|c| c.is_ascii_hexdigit())
        .then(|| Release {
            version,
            url: format!("https://github.com{path}"),
            size: 0,
            sha256: sha.to_ascii_lowercase(),
        })
}

/// The latest release as shown on github.com.
fn web_latest() -> Result<Option<Release>, String> {
    let page = get_text(&format!("{WEB}/latest"))?;
    let version = between(&page, "<title>", "</title>")
        .and_then(sender_version)
        .or_else(|| sender_version(&page));
    let tag = between(&page, "/releases/expanded_assets/", "\"");
    let (Some(version), Some(tag)) = (version, tag) else {
        return Ok(None);
    };
    let assets = get_text(&format!("{WEB}/expanded_assets/{tag}"))?;
    Ok(page_release(version, &assets))
}

pub fn check(api: &str) -> Result<Option<Release>, String> {
    let list = get_text(api).and_then(|t| {
        serde_json::from_str::<Value>(&t).map_err(|e| format!("bad release list: {e}"))
    });
    let found = match list {
        Ok(json) => newest(&json),
        Err(_) if api == API => web_latest()?,
        Err(e) => return Err(e),
    };
    Ok(found.filter(|r| is_newer(&r.version, env!("CARGO_PKG_VERSION"))))
}

fn sibling(exe: &Path, ext: &str) -> PathBuf {
    let mut name = exe.as_os_str().to_owned();
    name.push(ext);
    name.into()
}

/// Downloads next to the exe and verifies the file. Returns its path.
pub fn download(
    rel: &Release,
    exe: &Path,
    mut progress: impl FnMut(u32),
) -> Result<PathBuf, String> {
    let trusted = rel.url.starts_with(DOWNLOADS) || cfg!(debug_assertions);
    if !trusted || rel.size > MAX_SIZE {
        return Err("unexpected download in the release".into());
    }
    let path = sibling(exe, ".new");
    let res = fetch(rel, &path, &mut progress);
    if res.is_err() {
        let _ = std::fs::remove_file(&path);
    }
    res.map(|_| path)
}

fn fetch(rel: &Release, path: &Path, progress: &mut dyn FnMut(u32)) -> Result<(), String> {
    // Created first: a read-only folder should fail before the download.
    let mut out = std::fs::File::create(path)
        .map_err(|e| format!("cannot write to the app folder: {e}"))?;
    let mut resp = agent()
        .get(&rel.url)
        .call()
        .map_err(|e| format!("download failed: {e}"))?;
    let total = match rel.size {
        0 => resp.body().content_length().unwrap_or(0),
        n => n,
    };
    // One byte over the limit is enough to notice a wrong file.
    let limit = if rel.size == 0 { MAX_SIZE } else { rel.size };
    let mut body = resp.body_mut().as_reader().take(limit + 1);
    let mut hash = Sha256::new();
    let mut buf = vec![0u8; 64 * 1024];
    let mut done = 0u64;
    loop {
        let n = body
            .read(&mut buf)
            .map_err(|e| format!("download failed: {e}"))?;
        if n == 0 {
            break;
        }
        if done == 0 && !buf[..n].starts_with(b"MZ") {
            return Err("the downloaded file is not a Windows program".into());
        }
        hash.update(&buf[..n]);
        out.write_all(&buf[..n])
            .map_err(|e| format!("cannot save the update: {e}"))?;
        done += n as u64;
        progress((done * 100).checked_div(total).unwrap_or(0).min(100) as u32);
    }
    out.sync_all()
        .map_err(|e| format!("cannot save the update: {e}"))?;
    let sha: String = hash.finalize().iter().map(|b| format!("{b:02x}")).collect();
    if (rel.size != 0 && done != rel.size) || sha != rel.sha256 {
        return Err("the downloaded file is damaged (checksum mismatch)".into());
    }
    Ok(())
}

/// Puts the new file in place of the running exe, or leaves everything as is.
pub fn swap(exe: &Path, new: &Path) -> Result<(), String> {
    let old = sibling(exe, ".old");
    let _ = std::fs::remove_file(&old);
    std::fs::rename(exe, &old).map_err(|e| format!("cannot replace the app: {e}"))?;
    if let Err(e) = std::fs::rename(new, exe) {
        let _ = std::fs::rename(&old, exe);
        let _ = std::fs::remove_file(new);
        return Err(format!("cannot replace the app: {e}"));
    }
    Ok(())
}

/// Removes what a previous update left behind.
pub fn cleanup(exe: &Path) {
    let _ = std::fs::remove_file(sibling(exe, ".new"));
    let old = sibling(exe, ".old");
    for _ in 0..20 {
        if !old.exists() || std::fs::remove_file(&old).is_ok() {
            return;
        }
        std::thread::sleep(Duration::from_millis(500)); // still shutting down
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use serde_json::json;

    fn rel(name: &str, body: &str, asset: &str, digest: Value) -> Value {
        json!({ "name": name, "body": body, "draft": false, "prerelease": false,
            "assets": [{ "name": "ps4hub.pkg", "size": 1, "browser_download_url": "p", "digest": "sha256:00" },
                       { "name": asset, "size": 5, "browser_download_url": "u", "digest": digest }] })
    }

    #[test]
    fn versions() {
        assert!(is_newer("1.10.0", "1.9.9"));
        assert!(is_newer("1.2", "1.1.9"));
        assert!(!is_newer("1.2", "1.2.0"));
        assert!(!is_newer("1.0.0", "1.1.0"));
        assert_eq!(
            sender_version("PS4Hub v1.30 & PS4-PS5 Package Sender v1.1.0").as_deref(),
            Some("1.1.0")
        );
        assert_eq!(sender_version("PS4Hub v1.31"), None);
        assert_eq!(
            sender_version("and Package Sender v2.0. Bug fixes").as_deref(),
            Some("2.0")
        );
    }

    #[test]
    fn picks_newest_sender_release() {
        let d = json!("sha256:ABCD");
        let mut beta = rel("PS4Hub v2 & Package Sender v9.0.0", "", ASSET, d.clone());
        beta["prerelease"] = json!(true);
        let list = json!([
            beta,
            rel("PS4Hub v1.32", "only the console app", "other.zip", d.clone()),
            rel("PS4Hub v1.31 & Package Sender v1.4.0", "", ASSET, Value::Null),
            rel("PS4Hub v1.31", "and PS4-PS5 Package Sender v1.3.0 (x64)", ASSET, d.clone()),
            rel("PS4Hub v1.30 & Package Sender v1.1.0", "", ASSET, d),
        ]);
        let r = newest(&list).unwrap();
        assert_eq!((r.version.as_str(), r.sha256.as_str()), ("1.3.0", "abcd"));
        assert_eq!(newest(&json!({ "message": "rate limited" })), None);
        assert_eq!(newest(&json!([])), None);
    }

    #[test]
    fn reads_the_release_page() {
        let sha = "AB".repeat(32);
        let p = "/laroping/ps4hub/releases/download/v1.31";
        let html = format!(
            "<a href=\"{p}/ps4hub.pkg\">sha256:{}</a><a href=\"{p}/{ASSET}\">x</a> sha256:{sha}<b>",
            "00".repeat(32)
        );
        let r = page_release("1.2.0".into(), &html).unwrap();
        assert_eq!(r.url, format!("https://github.com{p}/{ASSET}"));
        assert_eq!((r.size, r.sha256), (0, sha.to_lowercase()));
        // Without a checksum, or from another repository, it is not used.
        assert!(page_release("1".into(), &html.replace(&sha, "none")).is_none());
        assert!(page_release("1".into(), &html.replace("laroping", "other")).is_none());
    }

    #[test]
    fn swap_replaces_or_rolls_back() {
        let dir = std::env::temp_dir().join("pkgsender-swap");
        let _ = std::fs::remove_dir_all(&dir);
        std::fs::create_dir_all(&dir).unwrap();
        let exe = dir.join("app.exe");
        std::fs::write(&exe, "one").unwrap();
        assert!(swap(&exe, &dir.join("missing")).is_err());
        assert_eq!(std::fs::read(&exe).unwrap(), b"one");
        let new = sibling(&exe, ".new");
        std::fs::write(&new, "two").unwrap();
        swap(&exe, &new).unwrap();
        assert_eq!(std::fs::read(&exe).unwrap(), b"two");
        assert_eq!(std::fs::read(sibling(&exe, ".old")).unwrap(), b"one");
        cleanup(&exe);
        assert_eq!(std::fs::read_dir(&dir).unwrap().count(), 1);
    }

    /// Real GitHub: list the releases, download the exe, verify it.
    #[test]
    #[ignore]
    fn github_download() {
        let mut r = web_latest().unwrap().unwrap();
        if let Ok(text) = get_text(API) {
            let api = newest(&serde_json::from_str(&text).unwrap()).unwrap();
            assert_eq!((&api.version, &api.url, &api.sha256), (&r.version, &r.url, &r.sha256));
            r = api;
        } else {
            println!("API limit reached, tested the release page only");
        }
        assert!(r.url.starts_with(DOWNLOADS), "{}", r.url);
        let dir = std::env::temp_dir().join("pkgsender-github");
        std::fs::create_dir_all(&dir).unwrap();
        let exe = dir.join("app.exe");
        let mut last = 0;
        let file = download(&r, &exe, |p| last = p).unwrap();
        assert_eq!(last, 100);
        assert!(r.size == 0 || std::fs::metadata(&file).unwrap().len() == r.size);
        r.sha256 = "00".into();
        assert!(download(&r, &exe, |_| {}).unwrap_err().contains("checksum"));
        assert!(!file.exists(), "a bad download must not stay on disk");
        let _ = std::fs::remove_dir_all(&dir);
    }
}
