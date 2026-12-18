#!/usr/bin/env python3
"""Pack signed score catalog metadata or atomically publish a verified offline release.

Requires Python 3, cryptography and a POSIX filesystem (directory locks + fsync).
An operator supplies an Ed25519 PEM key. Never put private keys in a served tree.

  release.py pin public.pem
  release.py pack catalog.json staging --sequence 17 --key private.pem
  release.py publish staging public-site --trust-key public.pem

Serve only public-site/ as static files. Pin the output of `pin` and the site's
HTTPS directory URL when building score. Rotation: ship overlapping public pins,
publish at a higher sequence under the new key, then retire the old pin. Rollback:
pack the previous input with a NEW sequence. Old objects are never deleted here.
"""
import argparse
import base64
from contextlib import contextmanager
import fcntl
import getpass
import hashlib
import json
import os
from pathlib import Path
import re
import sys
import tempfile
import zlib

from cryptography.exceptions import InvalidSignature
from cryptography.hazmat.primitives import serialization
from cryptography.hazmat.primitives.asymmetric.ed25519 import Ed25519PrivateKey, Ed25519PublicKey

DOMAIN = 'org.ossia.score.catalog.channel'
CHANNEL_MAX = 8192
INDEX_MAX = 256 * 1024
SHARD_MAX = 16 * 1024**2
TARGET = 1024**2
TOTAL_MAX = 64 * 1024**2
MAX_SHARDS = 128
MAX_ROWS = 100000
MAX_FILES = 20000
MAX_SEQ = 2**31 - 1
SHA = re.compile(r'[0-9a-f]{64}')
ID = re.compile(r'[a-z0-9][a-z0-9-]{0,254}')


def require(test, reason):
    if not test:
        raise ValueError(reason)


def encode(obj):
    return json.dumps(obj, sort_keys=True, separators=(',', ':'), ensure_ascii=False,
                      allow_nan=False).encode('utf-8')


def digest(data):
    return hashlib.sha256(data).hexdigest()


def bounded(path, limit):
    with path.open('rb') as f:
        data = f.read(limit + 1)
    require(len(data) <= limit, f'file exceeds byte limit: {path}')
    return data


def integer(n, limit):
    return type(n) is int and 0 < n <= limit


def descriptor(data, raw):
    return {'sha256': digest(data), 'size': len(data), 'rawSize': len(raw)}


def descriptor_ok(ref, limit):
    return (isinstance(ref, dict) and isinstance(ref.get('sha256'), str)
            and SHA.fullmatch(ref['sha256']) and integer(ref.get('size'), limit)
            and integer(ref.get('rawSize'), limit))


def channel(envelope, keys):
    wrapper = json.loads(envelope)
    signed = base64.b64decode(wrapper['payload'], validate=True)
    signature = bytes.fromhex(wrapper['signature'])
    for key in keys:
        try:
            key.verify(signature, signed)
            break
        except InvalidSignature:
            pass
    else:
        raise ValueError('untrusted channel signature')
    ch = json.loads(signed)
    require(ch['type'] == DOMAIN and integer(ch['schema'], 1) and integer(ch['minReader'], 1)
            and integer(ch['sequence'], MAX_SEQ), 'unsupported channel or sequence')
    require(descriptor_ok(ch['index'], INDEX_MAX) and SHA.fullmatch(ch['catalogSha256'])
            and integer(ch['catalogSize'], TOTAL_MAX), 'invalid channel limits')
    return ch


def public_key(path):
    key = serialization.load_pem_public_key(bounded(path, 16384))
    require(isinstance(key, Ed25519PublicKey), 'expected Ed25519 public PEM')
    return key


def private_key(path):
    pem = bounded(path, 16384)
    password = getpass.getpass('Private key passphrase: ').encode() if b'ENCRYPTED' in pem else None
    key = serialization.load_pem_private_key(pem, password=password)
    require(isinstance(key, Ed25519PrivateKey), 'expected Ed25519 private PEM')
    return key


def check_row(row, seen):
    require(isinstance(row, dict) and isinstance(row.get('id'), str) and ID.fullmatch(row['id'])
            and row['id'] not in seen and isinstance(row.get('name'), str) and row['name'].strip()
            and row.get('kind') in ('candidate', 'dataset', 'preset'), 'invalid or duplicate catalog row')
    seen.add(row['id'])


def pack(catalog, sequence, key):
    require(integer(sequence, MAX_SEQ), 'sequence outside supported range')
    doc = json.loads(bounded(catalog, TOTAL_MAX))
    require(type(doc.get('schema')) is int and doc['schema'] == 1, 'unsupported catalog')
    rows = doc.pop('items')
    require(isinstance(rows, list) and len(rows) <= MAX_ROWS, 'invalid catalog items')
    seen = set()
    for row in rows:
        check_row(row, seen)
    header = encode(doc)[:-1] + b',"items":['
    total = len(header) + 2
    checksum = hashlib.sha256(header)
    refs, objects, parts = [], {}, []
    part_size, pack_name = 2, None

    def group():
        raw = b'[' + b','.join(parts) + b']'
        blob = zlib.compress(raw, 9)
        ref = descriptor(blob, raw)
        require(descriptor_ok(ref, SHARD_MAX), 'shard exceeds size limit')
        refs.append(ref)
        objects[ref['sha256']] = blob
        require(len(refs) <= MAX_SHARDS, 'too many shards')

    for i, row in enumerate(sorted(rows, key=lambda r: (r.get('pack', ''), r['id']))):
        encoded = encode(row)
        if parts and (part_size + len(encoded) + 1 > TARGET or pack_name != row.get('pack', '')):
            group()
            parts, part_size = [], 2
        parts.append(encoded)
        part_size += len(encoded) + 1
        pack_name = row.get('pack', '')
        if i:
            checksum.update(b',')
        checksum.update(encoded)
        total += len(encoded) + bool(i)
        require(total <= TOTAL_MAX, 'expanded catalog exceeds size limit')
    if parts:
        group()
    checksum.update(b']}')
    raw = encode({'schema': 1, 'header': header.decode('utf-8'), 'shards': refs})
    blob = zlib.compress(raw, 9)
    index = descriptor(blob, raw)
    require(descriptor_ok(index, INDEX_MAX), 'index directory exceeds size limit')
    objects[index['sha256']] = blob
    signed = encode({'type': DOMAIN, 'schema': 1, 'minReader': 1, 'sequence': sequence,
                     'index': index, 'catalogSize': total, 'catalogSha256': checksum.hexdigest()})
    envelope = encode({'payload': base64.b64encode(signed).decode('ascii'), 'signature': key.sign(signed).hex()})
    return envelope, objects


def load_release(src, keys):
    envelope = bounded(src / 'channel.json', CHANNEL_MAX)
    ch = channel(envelope, keys)
    objects = {}

    def fetch(ref, limit):
        require(descriptor_ok(ref, limit), 'invalid object descriptor')
        blob = bounded(src / 'objects' / ref['sha256'], ref['size'])
        require(len(blob) == ref['size'] and digest(blob) == ref['sha256'], 'object digest/size mismatch')
        decoder = zlib.decompressobj()
        raw = decoder.decompress(blob, ref['rawSize'] + 1)
        require(decoder.eof and not decoder.unused_data and len(raw) == ref['rawSize'], 'invalid compressed object')
        objects[ref['sha256']] = blob
        return raw

    index = json.loads(fetch(ch['index'], INDEX_MAX))
    refs, header = index['shards'], index['header'].encode('utf-8')
    require(integer(index['schema'], 1) and isinstance(refs, list) and len(refs) <= MAX_SHARDS,
            'invalid index schema or shard count')
    require(header.endswith(b',"items":[') and json.loads(header + b']}')['schema'] == 1, 'invalid catalog header')
    checksum, total, seen = hashlib.sha256(header), len(header) + 2, set()
    wire_budget = TOTAL_MAX + 1024**2
    for i, ref in enumerate(refs):
        require(descriptor_ok(ref, SHARD_MAX) and ref['size'] <= wire_budget
                and ref['rawSize'] - 2 <= ch['catalogSize'] - (total - 2), 'invalid shard limits')
        wire_budget -= ref['size']
        raw = fetch(ref, SHARD_MAX)
        require(raw.startswith(b'[') and raw.endswith(b']'), 'invalid shard')
        rows = json.loads(raw)
        require(isinstance(rows, list) and rows and len(rows) + len(seen) <= MAX_ROWS, 'invalid shard rows')
        for row in rows:
            check_row(row, seen)
        total += len(raw) - 2 + bool(i)
        require(total <= ch['catalogSize'], 'invalid expanded catalog length')
        if i:
            checksum.update(b',')
        checksum.update(memoryview(raw)[1:-1])
    checksum.update(b']}')
    require(total == ch['catalogSize'] and checksum.hexdigest() == ch['catalogSha256'], 'catalog digest/size mismatch')
    return envelope, objects


@contextmanager
def directory_fd(path):
    fd = os.open(path, os.O_RDONLY | os.O_DIRECTORY)
    try:
        yield fd
    finally:
        os.close(fd)


def activate(site, envelope, objects, keys):
    ch = channel(envelope, keys)
    site.mkdir(parents=True, exist_ok=True)
    with directory_fd(site) as root_fd:
        fcntl.flock(root_fd, fcntl.LOCK_EX)
        for entry in site.iterdir():
            require(entry.name in ('objects', 'channel.json') and not entry.is_symlink(),
                    f'expected a dedicated release directory; unexpected entry: {entry}')
        pointer = site / 'channel.json'
        if pointer.exists():
            old = channel(bounded(pointer, CHANNEL_MAX), keys)
            require(ch['sequence'] > old['sequence'] or ch == old, 'release replay or sequence conflict')
        store = site / 'objects'
        store.mkdir(exist_ok=True)
        stored = set()
        for entry in store.iterdir():
            require(SHA.fullmatch(entry.name) and not entry.is_symlink() and entry.is_file(),
                    f'unexpected immutable object entry: {entry}')
            stored.add(entry.name)
            require(len(stored) < MAX_FILES, 'retained objects exceed static site file budget')
        require(len(stored | objects.keys()) + 1 <= MAX_FILES, 'retained objects exceed static site file budget')
        # Temps are never referenced. Objects are create-only; the sole mutable name is channel.json.
        def put(path, data, immutable):
            tmp = None
            try:
                with tempfile.NamedTemporaryFile(dir=path.parent, delete=False) as f:
                    tmp = Path(f.name)
                    f.write(data)
                    f.flush()
                    os.fchmod(f.fileno(), 0o644)
                    os.fsync(f.fileno())
                if immutable:
                    os.link(tmp, path)
                else:
                    os.replace(tmp, path)
            finally:
                if tmp is not None:
                    tmp.unlink(missing_ok=True)

        for name, blob in objects.items():
            path = store / name
            if name in stored:
                require(bounded(path, len(blob)) == blob, 'existing immutable object differs')
            else:
                put(path, blob, True)
        with directory_fd(store) as fd:
            os.fsync(fd)
        os.fsync(root_fd)
        put(pointer, envelope, False)
        os.fsync(root_fd)
    print(f"sequence={ch['sequence']} catalog={ch['catalogSha256']} bytes={ch['catalogSize']} objects={len(objects)}")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    subs = parser.add_subparsers(dest='cmd', required=True)
    pin = subs.add_parser('pin', help='print distributor build pin for a public PEM')
    pin.add_argument('public', type=Path)
    make = subs.add_parser('pack', help='pack metadata only; never opens model or media paths')
    make.add_argument('catalog', type=Path)
    make.add_argument('site', type=Path)
    make.add_argument('--sequence', type=int, required=True)
    make.add_argument('--key', type=Path, required=True)
    make.add_argument('--trust-key', action='append', type=Path, default=[], help='also trust previous signer when rotating')
    publish = subs.add_parser('publish', help='verify all objects before activating a local static site')
    publish.add_argument('release', type=Path)
    publish.add_argument('site', type=Path)
    publish.add_argument('--trust-key', action='append', type=Path, required=True)
    args = parser.parse_args()
    if args.cmd == 'pin':
        print(public_key(args.public).public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw).hex())
        return
    keys = list(map(public_key, args.trust_key))
    if args.cmd == 'pack':
        require(not args.key.resolve().is_relative_to(args.site.resolve()), 'private key inside publication directory')
        key = private_key(args.key)
        envelope, objects = pack(args.catalog, args.sequence, key)
        keys.append(key.public_key())
    else:
        envelope, objects = load_release(args.release, keys)
    activate(args.site, envelope, objects, keys)


if __name__ == '__main__':
    try:
        main()
    except (OSError, ValueError, KeyError, TypeError, zlib.error) as e:
        sys.exit(f'catalog release: {e}')
