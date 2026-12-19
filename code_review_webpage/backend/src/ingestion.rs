use std::path::{Component, Path};

/// Resource caps for untrusted public repository snapshots (Principle 6 & Security Policy).
#[derive(Debug, Clone)]
pub struct IngestionLimits {
    pub max_archive_bytes: usize,
    pub max_unpacked_bytes: usize,
    pub max_file_count: usize,
    pub max_single_file_bytes: usize,
}

impl Default for IngestionLimits {
    fn default() -> Self {
        Self {
            max_archive_bytes: 25 * 1024 * 1024,     // 25 MiB compressed archive
            max_unpacked_bytes: 100 * 1024 * 1024,   // 100 MiB total source text
            max_file_count: 10_000,
            max_single_file_bytes: 1024 * 1024,      // 1 MiB per source file
        }
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct VerifiedGitHubTarget {
    pub owner: String,
    pub repo: String,
}

/// Validates that the URL strictly targets `https://github.com/<owner>/<repo>`
/// without credentials, arbitrary hosts, or path traversal characters.
pub fn validate_github_url(raw: &str) -> Result<VerifiedGitHubTarget, &'static str> {
    let trimmed = raw.trim();
    let rest = trimmed
        .strip_prefix("https://github.com/")
        .ok_or("Only public https://github.com/<owner>/<repo> URLs are permitted")?;

    if rest.contains('@') || rest.contains('?') || rest.contains('#') {
        return Err("Query strings, fragments, and credentials are not allowed");
    }

    let mut parts = rest.split('/').filter(|s| !s.is_empty());
    let owner = parts.next().ok_or("Missing repository owner")?;
    let raw_repo = parts.next().ok_or("Missing repository name")?;
    let repo = raw_repo.strip_suffix(".git").unwrap_or(raw_repo);

    if !is_safe_slug(owner) || !is_safe_slug(repo) {
        return Err("Invalid GitHub owner or repository slug");
    }

    Ok(VerifiedGitHubTarget {
        owner: owner.to_string(),
        repo: repo.to_string(),
    })
}

/// Ensures an archive entry path cannot escape into parent directories or absolute paths.
pub fn is_safe_archive_entry_path(path: &Path) -> bool {
    !path.is_absolute()
        && path
            .components()
            .all(|c| matches!(c, Component::Normal(_)))
}

fn is_safe_slug(s: &str) -> bool {
    !s.is_empty()
        && s.len() <= 100
        && s != "."
        && s != ".."
        && s.bytes()
            .all(|b| b.is_ascii_alphanumeric() || matches!(b, b'_' | b'-' | b'.'))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn rejects_non_github_or_malicious_urls() {
        assert!(validate_github_url("http://github.com/rust-lang/rust").is_err());
        assert!(validate_github_url("https://evil.example.com/a/b").is_err());
        assert!(validate_github_url("https://github.com/../etc").is_err());
        assert!(validate_github_url("https://user:token@github.com/a/b").is_err());
    }

    #[test]
    fn accepts_clean_github_repo_url() {
        let target = validate_github_url("https://github.com/BurntSushi/ripgrep.git").unwrap();
        assert_eq!(target.owner, "BurntSushi");
        assert_eq!(target.repo, "ripgrep");
    }
}
