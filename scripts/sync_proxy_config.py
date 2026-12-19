#!/usr/bin/env python3
"""Extract monitoring fields from a Clash block-style proxies list, without copying credentials."""

import argparse
import ipaddress
import json
import os
import re
import secrets
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "server"))
from proxy import check_agent_config, check_hub_config, write_private_json

DEFAULT_TRANSITS = "pro-香港-01,直连-香港01,lite-台湾01,lite-日本01,pro-新加坡01"
REGIONS = {"香港": "HK", "台湾": "TW", "日本": "JP", "新加坡": "SG"}
FIELD = re.compile(r"(name|server|port|servername)\s*:\s*(.+)")
SCALAR = re.compile(r"""("(?:\\.|[^"\\])*"|'(?:''|[^'])*'|[^"'#][^#]*?)(?:\s+#.*)?\s*$""")
FLAG_PREFIX = re.compile(r"^[\U0001F1E6-\U0001F1FF]{2}\s+")


def scalar(text):
    match = SCALAR.fullmatch(text)
    if not match:
        raise ValueError("unsupported scalar in proxies list")
    value = match[1].strip()
    if value.startswith('"'):
        return json.loads(value)
    if value.startswith("'"):
        return value[1:-1].replace("''", "'")
    return value


def read_nodes(text, selected):
    """Read only direct monitoring keys. Nested REALITY/transport options are skipped."""
    lines = iter(text.splitlines())
    if not any(re.fullmatch(r"proxies\s*:\s*(?:#.*)?", line) for line in lines):
        raise ValueError("missing block-style proxies list")
    nodes = {}
    entry_indent = None
    entry = {}

    def keep_entry():
        key = entry.get("name", "")
        if key not in selected:
            key = FLAG_PREFIX.sub("", key)
        if key not in selected:
            return
        if key in nodes:
            raise ValueError("duplicate selected proxy node")
        nodes[key] = entry

    for line in lines:
        value = line.lstrip()
        if not value or value.startswith("#"):
            continue
        indent = len(line) - len(value)
        if indent == 0 and not value.startswith("- "):
            break
        if value.startswith("- ") and (entry_indent is None or indent == entry_indent):
            keep_entry()
            entry_indent = indent
            entry = {}
            value = value[2:].lstrip()
        elif entry_indent is None or indent != entry_indent + 2:
            continue
        if match := FIELD.fullmatch(value):
            entry[match[1]] = scalar(match[2])
    keep_entry()
    if selected - nodes.keys():
        raise ValueError("one or more selected nodes are absent")
    return nodes


def region_for(name):
    for label, code in REGIONS.items():
        if label in name or re.search(rf"\b{code}\b", name, re.I):
            return code
    raise ValueError("use a transit name containing HK, TW, JP, SG or its Chinese region")


def configurations(text, aws_name, transit_names, quota, reset_day, hub_url):
    if len(transit_names) > 6 or len(set(transit_names)) != len(transit_names) or aws_name in transit_names:
        raise ValueError("choose up to six distinct transit nodes")
    nodes = read_nodes(text, {aws_name, *transit_names})
    aws = nodes[aws_name]
    try:
        endpoint = str(ipaddress.ip_address(aws["server"]))
        port = int(aws["port"])
        sni = aws["servername"]
        transits = [
            {"name": name, "region": region_for(name), "host": nodes[name]["server"], "port": int(nodes[name]["port"])}
            for name in transit_names
        ]
    except (KeyError, ValueError):
        raise ValueError("selected nodes need a server and port, and AWS needs an IP and servername") from None
    hub = check_hub_config({
        "enabled": True, "name": aws_name,
        "aws": {"host": endpoint, "port": port, "sni": sni, "expected_ip": endpoint, "quota_gb": quota},
        "transits": transits,
    })
    agent = check_agent_config({
        "name": aws_name, "hub_url": hub_url, "expected_ip": endpoint, "xray_port": port,
        "quota_gb": quota, "reset_day": reset_day,
    })
    return hub, agent


def write_configs(directory, hub, agent):
    directory.mkdir(mode=0o700, parents=True, exist_ok=True)
    token = directory / "proxy_token"
    try:
        fd = os.open(token, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    except FileExistsError:
        if token.is_symlink() or not token.is_file() or not token.read_text().strip():
            raise ValueError("existing proxy_token must be a nonempty private file")
        token.chmod(0o600)
    else:
        with os.fdopen(fd, "w") as f:
            f.write(secrets.token_hex(24) + "\n")
    write_private_json(directory / "proxy.json", hub)
    write_private_json(directory / "proxy_agent.json", agent)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("profile", type=Path)
    parser.add_argument("--aws-name", default="AWS-Oregon")
    parser.add_argument("--transits", default=DEFAULT_TRANSITS)
    parser.add_argument("--quota-gb", type=int, default=1024)
    parser.add_argument("--reset-day", type=int, default=1)
    parser.add_argument("--hub-url", help="defaults to the firmware's DASH_HUB_BASE")
    args = parser.parse_args()
    try:
        hub_url = args.hub_url
        if not hub_url:
            match = re.search(r'^#define DASH_HUB_BASE "([^"]+)"', (ROOT / "main/app.h").read_text(), re.M)
            if not match:
                raise ValueError("provide --hub-url")
            hub_url = match[1]
        transits = [name.strip() for name in args.transits.split(",") if name.strip()]
        hub, agent = configurations(args.profile.read_text(encoding="utf-8-sig"), args.aws_name, transits,
                                    args.quota_gb, args.reset_day, hub_url)
        write_configs(ROOT / "server/secrets", hub, agent)
    except (OSError, UnicodeError, ValueError) as e:
        # Validation can see private hostnames and node values. Keep errors detail-free here.
        parser.exit(1, f"Proxy config sync failed ({type(e).__name__}). Check the profile, selected names and local secret files.\n")
    print(f"Wrote Hub and Agent configs for {len(transits)} transit nodes under server/secrets/.")


if __name__ == "__main__":
    main()
