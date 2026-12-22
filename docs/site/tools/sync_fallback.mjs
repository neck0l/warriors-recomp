#!/usr/bin/env node
/*
 * sync_fallback.mjs - refresh the inline fallback blocks in docs/site/index.html
 * from docs/site/data/tracker.json using the exact renderers in docs/site/site.js.
 *
 * This is optional: over HTTP (GitHub Pages, python -m http.server) the page
 * fetches data/tracker.json at load time. The inline fallback is what file://
 * previews and no-JS visitors see, so run this after editing tracker.json.
 *
 *   node docs/site/tools/sync_fallback.mjs
 */
import { createRequire } from "node:module";
import { readFileSync, writeFileSync, existsSync } from "node:fs";
import { dirname, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const here = dirname(fileURLToPath(import.meta.url));
const siteDir = resolve(here, "..");
const indexPath = resolve(siteDir, "index.html");
const dataPath = resolve(siteDir, "data", "tracker.json");

if (!existsSync(indexPath)) {
  console.error("sync_fallback: docs/site/index.html not found at " + indexPath);
  process.exit(1);
}

const require = createRequire(import.meta.url);
const tracker = require(resolve(siteDir, "site.js"));
const data = tracker.validate(JSON.parse(readFileSync(dataPath, "utf8")));

// Work in LF so Windows checkouts (core.autocrlf) only rewrite real content changes.
let html = readFileSync(indexPath, "utf8").replace(/\r\n/g, "\n");
let updated = 0;
let missing = 0;

for (const [name, render] of Object.entries(tracker.BLOCKS)) {
  const start = `<!-- fallback:${name}:start -->`;
  const end = `<!-- fallback:${name}:end -->`;
  const a = html.indexOf(start);
  const b = html.indexOf(end);
  if (a === -1 || b === -1 || b < a) {
    console.error(`sync_fallback: missing fallback markers for "${name}"`);
    missing += 1;
    continue;
  }
  const rendered = render(data, false);
  const next = html.slice(0, a + start.length) + "\n" + rendered + "\n" + html.slice(b);
  if (next !== html) {
    updated += 1;
    html = next;
  }
}

writeFileSync(indexPath, html, "utf8");
console.log(`sync_fallback: ${updated} block(s) refreshed, ${missing} missing marker(s). Source: docs/site/data/tracker.json`);
if (missing > 0) {
  process.exit(1);
}
