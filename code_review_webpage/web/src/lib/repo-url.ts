export interface ParsedGitHubTarget {
  owner: string;
  repo: string;
  ref?: string;
}

const SLUG_RE = /^[A-Za-z0-9_.-]{1,100}$/;

/**
 * Strictly validates a public GitHub repository URL before sending to the static ingestion API.
 * Rejects arbitrary hosts, credentials, or local file URLs.
 */
export function parseGitHubRepoUrl(raw: string): ParsedGitHubTarget | null {
  let url: URL;
  try {
    url = new URL(raw.trim());
  } catch {
    return null;
  }

  if (url.protocol !== "https:" || url.hostname !== "github.com") {
    return null;
  }
  if (url.username || url.password) {
    return null;
  }

  const segments = url.pathname.split("/").filter(Boolean);
  if (segments.length < 2) {
    return null;
  }

  const owner = segments[0];
  const repo = segments[1].replace(/\.git$/, "");
  if (!SLUG_RE.test(owner) || !SLUG_RE.test(repo)) {
    return null;
  }

  let ref: string | undefined;
  if (segments[2] === "tree" && segments[3] && SLUG_RE.test(segments[3])) {
    ref = segments[3];
  }

  return { owner, repo, ref };
}
