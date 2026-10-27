#!/usr/bin/env python3
"""deploy-website.py - publish the FDP Tools website to S3 + CloudFront.

Steps (each can be skipped):
  1. build     scripts/build-website.py -> web/site
  2. infra     aws cloudformation deploy infra/website.yaml (bucket, ACM
               certificate, CloudFront, Route 53 records); first run takes
               several minutes for certificate validation and distribution
  3. upload    aws s3 sync web/site -> the stack's bucket (--delete)
  4. refresh   CloudFront invalidation of /*
  5. check     HTTPS GET of the site URL

Settings: command line > FDP_WEB_* environment > web/config/website.yaml
(section "deploy") > defaults.  Uses the AWS CLI (v2) with --profile.
Python 3.9+, PyYAML.
"""

import argparse
import json
import os
import shlex
import subprocess
import sys
import time
import urllib.request

try:
    import yaml
except ImportError:  # pragma: no cover
    yaml = None

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
DEFAULTS = {
    "profile": "",
    "region": "us-east-1",
    "stack_name": "fdp-website",
    "domain_name": "fdp.andrewnorman.org",
    "hosted_zone_id": "Z2OL4WKH228GKD",
    "bucket_name": "fdp-andrewnorman-org-website",
    "price_class": "PriceClass_100",
    "site_dir": "web/site",
    "template": "infra/website.yaml",
}


def settings(args):
    s = dict(DEFAULTS)
    path = args.config or os.environ.get("FDP_WEB_CONFIG") or os.path.join(ROOT, "web", "config", "website.yaml")
    if os.path.isfile(path):
        if yaml is None:
            sys.exit("deploy-website: PyYAML is needed to read %s" % path)
        with open(path) as f:
            s.update({k: v for k, v in ((yaml.safe_load(f) or {}).get("deploy") or {}).items() if v is not None})
    for k in DEFAULTS:
        if os.environ.get("FDP_WEB_" + k.upper()):
            s[k] = os.environ["FDP_WEB_" + k.upper()]
    for k in DEFAULTS:
        v = getattr(args, k, None)
        if v is not None:
            s[k] = v
    return s


class Aws:
    def __init__(self, s, dry):
        self.base = ["aws", "--region", s["region"]] + (["--profile", s["profile"]] if s["profile"] else [])
        self.dry = dry

    def run(self, *argv, capture=False, mutating=True):
        cmd = self.base + list(argv)
        print("+ " + " ".join(shlex.quote(c) for c in cmd), flush=True)
        if self.dry and mutating:
            return ""
        r = subprocess.run(cmd, stdout=subprocess.PIPE if capture else None, text=True)
        if r.returncode != 0:
            sys.exit("deploy-website: command failed (exit %d)" % r.returncode)
        return r.stdout if capture else ""


def stack_outputs(aws, stack):
    out = aws.run("cloudformation", "describe-stacks", "--stack-name", stack, "--output", "json",
                  capture=True, mutating=False)
    stacks = json.loads(out or "{}").get("Stacks", [])
    return {o["OutputKey"]: o["OutputValue"] for o in (stacks[0].get("Outputs", []) if stacks else [])}


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0],
                                 formatter_class=argparse.RawDescriptionHelpFormatter, epilog=__doc__.split("\n\n", 1)[1])
    ap.add_argument("--config", help="YAML settings (default: web/config/website.yaml, $FDP_WEB_CONFIG)")
    ap.add_argument("--profile", help="AWS CLI profile (\"\" = default credential chain)")
    ap.add_argument("--region", help="AWS region of the stack (must be us-east-1)")
    ap.add_argument("--stack-name", dest="stack_name")
    ap.add_argument("--domain-name", dest="domain_name")
    ap.add_argument("--hosted-zone-id", dest="hosted_zone_id")
    ap.add_argument("--bucket-name", dest="bucket_name")
    ap.add_argument("--price-class", dest="price_class")
    ap.add_argument("--no-build", action="store_true", help="deploy web/site as it is")
    ap.add_argument("--no-infra", action="store_true", help="skip the CloudFormation deploy")
    ap.add_argument("--no-check", action="store_true", help="skip the final HTTPS check")
    ap.add_argument("-n", "--dry-run", action="store_true", help="print the AWS commands that change things, run only reads")
    args = ap.parse_args(argv)
    s = settings(args)
    aws = Aws(s, args.dry_run)
    site = os.path.join(ROOT, s["site_dir"])

    if not args.no_build:
        print("== build")
        subprocess.run([sys.executable, os.path.join(ROOT, "scripts", "build-website.py")], check=True)

    if not args.no_infra:
        print("== infrastructure (stack %s in %s)" % (s["stack_name"], s["region"]))
        aws.run("cloudformation", "deploy", "--template-file", os.path.join(ROOT, s["template"]),
                "--stack-name", s["stack_name"], "--no-fail-on-empty-changeset",
                "--parameter-overrides", "DomainName=" + s["domain_name"], "HostedZoneId=" + s["hosted_zone_id"],
                "BucketName=" + s["bucket_name"], "PriceClass=" + s["price_class"],
                "--tags", "project=fermi-data-platform-tools")

    out = stack_outputs(aws, s["stack_name"]) if not (args.dry_run and not args.no_infra) else {}
    bucket = out.get("BucketName", s["bucket_name"])
    dist = out.get("DistributionId", "<distribution-id>")
    url = out.get("SiteUrl", "https://%s/" % s["domain_name"])

    print("== upload to s3://%s" % bucket)
    aws.run("s3", "sync", site + "/", "s3://%s/" % bucket, "--delete", "--only-show-errors",
            "--cache-control", "public, max-age=300")

    print("== invalidate %s" % dist)
    aws.run("cloudfront", "create-invalidation", "--distribution-id", dist, "--paths", "/*", "--output", "text",
            "--query", "Invalidation.Id")

    if not args.no_check and not args.dry_run:
        print("== check %s" % url)
        for attempt in range(10):
            try:
                with urllib.request.urlopen(url, timeout=15) as r:
                    print("HTTP %d, %s" % (r.status, r.headers.get("content-type")))
                    break
            except Exception as e:  # DNS or the distribution may still be propagating
                print("not yet reachable (%s); retrying in 30 s" % e)
                time.sleep(30)
        else:
            print("deploy-website: %s did not answer yet; check again later" % url)
            return 1
    print("deployed: %s" % url)
    return 0


if __name__ == "__main__":
    sys.exit(main())
