#!/usr/bin/env python3
"""Rebuild catalog.tsv.z from official Objaverse 1.0 LVIS annotations, per-object
metadata and Git LFS pointers. No model or thumbnail downloads. Cache directory
argument is outside the source tree. Output is Qt qCompress framing (big endian
length + zlib); one UTF-8 TSV line per UID, sorted by title, then UID.
"""
import argparse
import concurrent.futures
import gzip
import hashlib
import json
import re
import struct
import time
import urllib.error
import urllib.parse
import urllib.request
import zlib
from collections import defaultdict
from pathlib import Path

REV = '556637099bf4fa79ea7b239d0d9c328b8a2e9ac8'
BASE = 'https://huggingface.co/datasets/allenai/objaverse/resolve/' + REV + '/'
API = 'https://huggingface.co/api/datasets/allenai/objaverse/'
LVIS_SHA = '20e51323d82caf2e8bca9f3b33322cfdf58d3a63c45d0c70ebb8683887aefdc5'
PATHS_SHA = 'db88ff78942613f10566ec4723fb8b8f558c37ffe8e78a8fc5428a20b93886a0'
HEX = r'[0-9a-f]{32}'
HASH = r'[0-9a-f]{64}'
MAX_GLB = 32 * 1024 * 1024
MAX_THUMB = 256 * 1024


def fetch(url, body=None):
    request = urllib.request.Request(url, data=None if body is None else json.dumps(body).encode(),
                                     headers={'Content-Type': 'application/json'})
    for attempt in range(4):
        try:
            with urllib.request.urlopen(request, timeout=90) as response:
                return response.read()
        except urllib.error.HTTPError as e:
            if e.code not in (429, 500, 502, 503, 504) or attempt == 3:
                raise
            time.sleep(int(e.headers.get('Retry-After', '30')))


def generate(cache):
    cache.mkdir(parents=True, exist_ok=True)

    def archive(name, digest):
        local = cache / Path(name).name
        data = local.read_bytes() if local.is_file() else fetch(BASE + name)
        if hashlib.sha256(data).hexdigest() != digest:
            raise ValueError('Wrong archive SHA-256: ' + name)
        if not local.exists():
            local.write_bytes(data)
        return json.loads(gzip.decompress(data))

    groups = defaultdict(list)
    categories = defaultdict(list)
    for category, members in archive('lvis-annotations.json.gz', LVIS_SHA).items():
        for uid in members:
            categories[uid].append(category.replace('_', ' '))
    paths = archive('object-paths.json.gz', PATHS_SHA)
    for uid in sorted(categories):
        shard = paths[uid].split('/')[1]
        assert re.fullmatch(f'{HEX}|[A-Za-z0-9]{{27}}', uid) and re.fullmatch(r'\d{3}-\d{3}', shard)
        assert paths[uid] == f'glbs/{shard}/{uid}.glb'
        groups[shard].append(uid)
    del paths
    metadata = {item['path']: item['lfs']['oid'] for item in
                json.loads(fetch(API + 'tree/' + REV + '/metadata?limit=1000'))}

    def clean(text):
        return ' '.join(text.split())

    def shard_rows(shard):
        name = f'metadata/{shard}.json.gz'
        annotations = archive(name, metadata[name])
        rows = {}
        for uid in groups[shard]:
            a = annotations[uid]
            if (a['uid'] != uid or a['license'] not in ('cc0', 'by') or
                    a.get('isDownloadable') is not True or a.get('isAgeRestricted') is not False):
                continue
            user = a['user']
            profile = urllib.parse.urlsplit(user['profileUrl'])
            if (profile.scheme, profile.netloc) != ('https', 'sketchfab.com'):
                continue
            if not re.fullmatch(r'/[A-Za-z0-9._%-]+', profile.path):
                continue
            title = clean(a['name'])
            creator = clean(user['displayName'] or user['username'])
            if not title or not creator:
                continue
            # A single real provider JPEG serves both the row and larger preview.
            # Reject redirects, signed URLs, oversized images and foreign paths.
            images = []
            for image in a.get('thumbnails', {}).get('images', []):
                stem = f'(?:{HEX}|{image["width"]}x{image["height"]})'
                match = re.fullmatch(f'https://media\\.sketchfab\\.com/models/{uid}/thumbnails/({HEX}/{stem}\\.jpeg)', image['url'])
                if (match and 0 < image['size'] <= MAX_THUMB and
                        0 < image['width'] <= 720 and 0 < image['height'] <= 720):
                    images.append((image['width'], match[1]))
            rows[uid] = [uid, shard, title, '; '.join(sorted(set(categories[uid]))), creator,
                         profile.path[1:], a['license'], max(images)[1] if images else '']
        del annotations
        uids = list(rows)
        out = []
        for start in range(0, len(uids), 800):
            batch = [f'glbs/{shard}/{uid}.glb' for uid in uids[start:start + 800]]
            cachefile = cache / f'files-{shard}-{hashlib.sha256(chr(10).join(batch).encode()).hexdigest()}.json'
            if not cachefile.exists():
                cachefile.write_bytes(fetch(API + 'paths-info/' + REV, {'paths': batch}))
            files = json.loads(cachefile.read_bytes())
            if {f['path'] for f in files} != set(batch):
                raise ValueError('Incomplete Git file metadata: ' + shard)
            for f in files:
                uid = Path(f['path']).stem
                lfs = f.get('lfs', {})
                if (0 < f['size'] <= MAX_GLB and lfs.get('size') == f['size'] and
                        re.fullmatch(HASH, lfs['oid']) and re.fullmatch(HASH, f['xetHash'])):
                    out.append(rows[uid] + [str(f['size']), lfs['oid'], f['xetHash']])
        return out

    with concurrent.futures.ThreadPoolExecutor(max_workers=3) as pool:
        rows = [row for batch in pool.map(shard_rows, sorted(groups)) for row in batch]
    rows.sort(key=lambda row: (row[2].casefold(), row[0]))
    return ''.join('\t'.join(row) + '\n' for row in rows).encode('utf-8')


if __name__ == '__main__':
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument('cache', type=Path)
    path = Path(__file__).with_name('catalog.tsv.z')
    raw = generate(cli.parse_args().cache)
    path.write_bytes(struct.pack('>I', len(raw)) + zlib.compress(raw, 9))
    print(f'{len(raw.splitlines())} licensed models; {path.stat().st_size} bundled bytes')
