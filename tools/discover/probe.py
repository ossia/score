#!/usr/bin/env python3
"""Maintainer-only, bounded review of public direct member routes (never run by score).

  probe.py catalog.json review.sqlite --origin https://approved-host --limit 4
  probe.py catalog.json review.sqlite --origin https://approved-host --limit 4 --verify-bytes

Prioritize changed or least recently probed routes. HEAD observes availability, never identity.
Only --verify-bytes streams payload bytes, never saves them. No credentials, environment
proxy, redirects, gated access, query tokens, deletion, or changes to the input catalog.
Use a separate explicit --origin for each reviewed origin; no default host or timer.
"""
import argparse
import datetime
import email.utils
import hashlib
import http.client
import json
from pathlib import Path
import re
import sqlite3
import ssl
import sys
import time
from urllib.parse import urlsplit


def origin(value):
    u = urlsplit(value)
    if (u.scheme != 'https' or not u.hostname or u.username is not None or u.password is not None
            or u.query or u.fragment or any(ord(c) < 33 or ord(c) > 126 for c in value)
            or '\\' in value or u.port == 0):
        raise ValueError('expected credential-free HTTPS URL without query or fragment')
    return (u.hostname.lower(), u.port or 443)


def approved(value):
    result = origin(value)
    if urlsplit(value).path not in ('', '/'):
        raise ValueError('--origin specifies a host, not a path')
    return result


def routes(path, origins):
    with path.open('rb') as f:
        data = f.read(64 * 1024**2 + 1)
    if len(data) > 64 * 1024**2:
        raise ValueError('catalog exceeds byte limit')
    doc = json.loads(data)
    if doc.get('schema') != 1 or not isinstance(doc.get('items'), list):
        raise ValueError('unsupported catalog schema')
    result = set()
    for row in doc['items']:
        for member in row.get('members', []):
            url = member.get('url')
            if not url or origin(url) not in origins:
                continue
            size, sha = member['size'], member['sha256']
            if type(size) is not int or size < 0 or size > 2**53 - 1 or not re.fullmatch('[0-9a-f]{64}', sha):
                raise ValueError('member with direct route lacks a valid byte lock')
            result.add((url, size, sha))
    return result


def backoff(header, now):
    try:
        if header and header.isdigit():
            seconds = int(header)
        else:
            when = email.utils.parsedate_to_datetime(header)
            seconds = int(when.timestamp() - now)
    except (AttributeError, TypeError, ValueError, OverflowError):
        seconds = 3600
    return max(1, seconds)


def inspect(route, get, context):
    url, size, expected = route
    host, port = origin(url)
    conn = http.client.HTTPSConnection(host, port, timeout=6, context=context)
    started = time.monotonic()
    try:
        conn.request('GET' if get else 'HEAD', urlsplit(url).path or '/', headers={'Accept-Encoding': 'identity'})
        with conn.getresponse() as reply:
            status, rest = reply.status, 0
            if status == 429:
                reason = 'rate-limited'
                rest = backoff(reply.getheader('Retry-After'), time.time())
            elif status in (401, 403): reason = 'access-restricted'
            elif status in (404, 410): reason = 'gone'
            elif 300 <= status < 400: reason = 'redirect-needs-review'
            elif status != 200: reason = 'http-error'
            elif reply.getheader('Content-Length') not in (None, str(size)): reason = 'length-mismatch'
            elif not get: reason = 'reachable-unverified'
            else:
                observed, n = hashlib.sha256(), 0
                while n <= size and time.monotonic() - started <= 20:
                    chunk = reply.read1(min(size + 1 - n, 128 * 1024))
                    if not chunk: break
                    observed.update(chunk); n += len(chunk)
                reason = ('timed-out' if time.monotonic() - started > 20 else
                          'length-mismatch' if n != size else
                          'bytes-verified' if observed.hexdigest() == expected else 'digest-mismatch')
            return status, reason, rest
    except (http.client.HTTPException, OSError):
        return None, 'transport-error', 0
    finally:
        conn.close()


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('catalog', type=Path); p.add_argument('database', type=Path)
    p.add_argument('--origin', action='append', required=True, type=approved)
    p.add_argument('--limit', type=int, default=4, help='maximum requests, 1–32')
    p.add_argument('--verify-bytes', action='store_true', help='GET when within the remaining byte budget')
    p.add_argument('--budget-mib', type=int, default=32, help='total GET budget per run, 1–256 MiB')
    p.add_argument('--ca', help='operator-provisioned CA PEM (default: system trust)')
    a = p.parse_args()
    if not 1 <= a.limit <= 32 or not 1 <= a.budget_mib <= 256: p.error('probe limits out of range')
    available = routes(a.catalog, set(a.origin))
    budget = a.budget_mib * 1024**2
    ctx = ssl.create_default_context(cafile=a.ca)
    now = int(time.time())
    checked = 0
    with sqlite3.connect(a.database) as db:
        db.execute('CREATE TABLE IF NOT EXISTS probes(url TEXT,size INTEGER,sha TEXT,checked INTEGER,http INTEGER,'
                   'status TEXT,verified INTEGER,PRIMARY KEY(url,size,sha)) WITHOUT ROWID')
        db.execute('CREATE TABLE IF NOT EXISTS cooldown(host TEXT,port INTEGER,until INTEGER,PRIMARY KEY(host,port)) WITHOUT ROWID')
        cooldown = {(h, p): until for h, p, until in db.execute('SELECT * FROM cooldown WHERE until>?', (now,))}
        times = {(u, n, s): t for u, n, s, t in db.execute('SELECT url,size,sha,checked FROM probes')}
        for route in sorted(available, key=lambda r: (times.get(r, -1), r)):
            url, size, sha = route
            host = origin(url)
            if checked >= a.limit: break
            if host in cooldown: continue
            # Allow one extra byte to detect an oversized chunked response, inside the budget.
            get = a.verify_bytes and size + 1 <= budget
            if get: budget -= size + 1
            http, status, wait = inspect(route, get, ctx)
            checked += 1
            timestamp = int(time.time())
            if wait:
                until = min(timestamp + wait, 2**63 - 1)
                db.execute('INSERT OR REPLACE INTO cooldown VALUES(?,?,?)', (*host, until))
                cooldown[host] = until
            db.execute('INSERT INTO probes VALUES(?,?,?,?,?,?,?) ON CONFLICT(url,size,sha) DO UPDATE SET '
                       'checked=excluded.checked,http=excluded.http,status=excluded.status,'
                       'verified=COALESCE(excluded.verified,probes.verified)',
                       (*route, timestamp, http, status, timestamp if status == 'bytes-verified' else None))
            db.commit()
            print(json.dumps(dict(url=url, sha256=sha, size=size, http=http, status=status,
                                  checked=datetime.datetime.fromtimestamp(timestamp, datetime.timezone.utc).isoformat())))
    print(f'{checked} requests; {len(available)} approved direct routes', file=sys.stderr)


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, TypeError, KeyError, sqlite3.Error) as e:
        sys.exit(f'catalog probe: {e}')
