#!/usr/bin/env python3
"""build-website.py - assemble the static FDP Tools website.

Reads the page fragments in web/src/pages/*.html, wraps each in
web/src/layout.html (navigation, header, footer), copies web/src/assets/ and
the screenshots from docs/images/, and writes the deployable site to
web/site/ together with sitemap.xml and sitemap.html.

Page fragments start with a front-matter block:

    <!--
    title: Token acquisition
    nav: Tokens          (navigation label; omit to keep the page out of the nav)
    order: 3             (position in the navigation and the sitemap)
    description: one sentence for <meta name="description"> and the sitemap
    -->

Settings come from web/config/website.yaml; command-line options override
FDP_WEB_* environment variables, which override the file (commandline >
environment > config file > defaults).  Python 3.9+, PyYAML.
"""

import argparse
import datetime
import html
import os
import re
import shutil
import sys

try:
    import yaml
except ImportError:  # pragma: no cover
    yaml = None

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
DEFAULTS = {
    "site_name": "FDP Tools",
    "base_url": "https://fdp.andrewnorman.org",
    "source_dir": "web/src",
    "output_dir": "web/site",
    "images_dir": "docs/images",
    "repository": "https://github.com/normanajn/Fermi-Data-Platform-Tools",
}


def load_settings(args):
    """defaults < web/config/website.yaml < FDP_WEB_* environment < command line."""
    s = dict(DEFAULTS)
    path = args.config or os.environ.get("FDP_WEB_CONFIG") or os.path.join(ROOT, "web", "config", "website.yaml")
    if os.path.isfile(path):
        if yaml is None:
            sys.exit("build-website: PyYAML is needed to read %s (pip install PyYAML)" % path)
        with open(path) as f:
            s.update({k: v for k, v in (yaml.safe_load(f) or {}).get("site", {}).items() if v is not None})
    for key in DEFAULTS:
        env = os.environ.get("FDP_WEB_" + key.upper())
        if env:
            s[key] = env
    for key in DEFAULTS:
        val = getattr(args, key, None)
        if val:
            s[key] = val
    return s


FRONT = re.compile(r"\A\s*<!--(.*?)-->\s*", re.S)


def read_page(path):
    with open(path, encoding="utf-8") as f:
        text = f.read()
    meta = {}
    m = FRONT.match(text)
    if m:
        for line in m.group(1).splitlines():
            if ":" in line:
                k, v = line.split(":", 1)
                meta[k.strip()] = v.strip()
        text = text[m.end():]
    meta.setdefault("title", os.path.splitext(os.path.basename(path))[0])
    meta["order"] = int(meta.get("order", 99))
    meta["file"] = os.path.basename(path)
    meta["body"] = text
    return meta


def nav_html(pages, current):
    items = []
    for p in pages:
        if not p.get("nav"):
            continue
        cur = ' aria-current="page"' if p["file"] == current else ""
        items.append('<li><a href="%s"%s>%s</a></li>' % (p["file"], cur, html.escape(p["nav"])))
    return "\n        ".join(items)


def sitemap_fragment(pages):
    rows = []
    for p in pages:
        rows.append('<tr><td><a href="%s">%s</a></td><td><code>/%s</code></td><td>%s</td></tr>'
                    % (p["file"], html.escape(p["title"]), p["file"], html.escape(p.get("description", ""))))
    return ("<h1>Sitemap</h1>\n<p>Every page of this site.  The site is static: each page is one file, served "
            "over HTTPS by CloudFront from a private S3 bucket.  A machine-readable list is in "
            '<a href="sitemap.xml"><code>sitemap.xml</code></a>.</p>\n'
            '<div class="table-wrap"><table>\n<thead><tr><th>Page</th><th>Path</th><th>Contents</th></tr></thead>\n'
            "<tbody>\n" + "\n".join(rows) + "\n</tbody></table></div>\n")


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--config", help="YAML settings file (default: web/config/website.yaml, $FDP_WEB_CONFIG)")
    ap.add_argument("--source-dir", dest="source_dir", help="page sources (default: web/src)")
    ap.add_argument("--output-dir", dest="output_dir", help="generated site (default: web/site)")
    ap.add_argument("--base-url", dest="base_url", help="public URL used in sitemap.xml")
    ap.add_argument("--images-dir", dest="images_dir", help="screenshots copied to images/ (default: docs/images)")
    ap.add_argument("-q", "--quiet", action="store_true", help="only print errors")
    args = ap.parse_args(argv)
    s = load_settings(args)

    src = os.path.join(ROOT, s["source_dir"])
    out = os.path.join(ROOT, s["output_dir"])
    with open(os.path.join(src, "layout.html"), encoding="utf-8") as f:
        layout = f.read()
    with open(os.path.join(ROOT, "VERSION")) as f:
        version = f.read().strip()
    today = datetime.date.today().isoformat()

    pages_dir = os.path.join(src, "pages")
    pages = sorted((read_page(os.path.join(pages_dir, n)) for n in os.listdir(pages_dir) if n.endswith(".html")),
                   key=lambda p: (p["order"], p["file"]))
    pages.append({"title": "Sitemap", "file": "sitemap.html", "order": 1000, "nav": "",
                  "description": "List of every page of this site.", "body": sitemap_fragment(pages)})

    # Fresh output directory: generated, never edited by hand.
    if os.path.isdir(out):
        shutil.rmtree(out)
    os.makedirs(out)
    for p in pages:
        page = (layout.replace("{{title}}", html.escape(p["title"]))
                .replace("{{site_name}}", html.escape(s["site_name"]))
                .replace("{{description}}", html.escape(p.get("description", "")))
                .replace("{{nav}}", nav_html(pages, p["file"]))
                .replace("{{content}}", p["body"])
                .replace("{{version}}", html.escape(version))
                .replace("{{built}}", today)
                .replace("{{repository}}", html.escape(s["repository"]))
                .replace("{{canonical}}", html.escape(s["base_url"].rstrip("/") + "/" + p["file"])))
        with open(os.path.join(out, p["file"]), "w", encoding="utf-8") as f:
            f.write(page)

    shutil.copytree(os.path.join(src, "assets"), os.path.join(out, "assets"))
    img_src = os.path.join(ROOT, s["images_dir"])
    if os.path.isdir(img_src):
        shutil.copytree(img_src, os.path.join(out, "images"))

    base = s["base_url"].rstrip("/")
    urls = "\n".join("  <url><loc>%s/%s</loc><lastmod>%s</lastmod></url>"
                     % (base, "" if p["file"] == "index.html" else p["file"], today)
                     for p in pages if p["file"] != "404.html")
    with open(os.path.join(out, "sitemap.xml"), "w", encoding="utf-8") as f:
        f.write('<?xml version="1.0" encoding="UTF-8"?>\n'
                '<urlset xmlns="http://www.sitemaps.org/schemas/sitemap/0.9">\n%s\n</urlset>\n' % urls)
    with open(os.path.join(out, "robots.txt"), "w") as f:
        f.write("User-agent: *\nAllow: /\nSitemap: %s/sitemap.xml\n" % base)

    if not args.quiet:
        print("build-website: %d pages, version %s -> %s" % (len(pages), version, os.path.relpath(out, ROOT)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
