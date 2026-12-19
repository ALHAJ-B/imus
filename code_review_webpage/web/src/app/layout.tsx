import type { Metadata } from "next";
import Link from "next/link";
import { ThemeToggle } from "@/components/ThemeToggle";
import "./globals.css";

export const metadata: Metadata = {
  title: "Imus — Structural Software Analysis & Benchmarks",
  description:
    "Published evaluation metrics and progressive, non-executing repository visualization for Imus.",
};

export default function RootLayout({
  children,
}: {
  children: React.ReactNode;
}) {
  return (
    <html lang="en">
      <body>
        <div className="site-shell">
          <header className="site-header">
            <Link className="brand" href="/">
              <span className="brand-mark">i</span>
              <span>imus<span className="brand-period">.</span></span>
            </Link>
            <nav className="nav-links" aria-label="Main navigation">
              <Link href="/benchmarks">Benchmarks</Link>
              <Link href="/inspect">Inspect repo</Link>
            </nav>
            <div className="header-actions">
              <ThemeToggle />
              <Link className="header-cta" href="/inspect">Start exploring <span aria-hidden="true">↗</span></Link>
            </div>
          </header>
          <main className="container">{children}</main>
          <footer className="site-footer">
            <Link className="footer-brand" href="/">imus.</Link>
            <span>Structural software analysis, with uncertainty made visible.</span>
            <span>Static-only · Open source</span>
          </footer>
        </div>
      </body>
    </html>
  );
}
