#!/usr/bin/env python3
"""Exercise the real Python publisher and compiled Qt/OpenSSL client with temporary keys.

Linux: python3 tools/discover/test_release.py [--catalog whole-zoo.json] [--output build-dir]
Requires pkg-config Qt6Network, OpenSSL Ed25519, a C++20 compiler,
Python cryptography, and loopback TLS. No deployed origin, system trust or score settings are changed.
"""
import argparse
import base64
import datetime as dt
import hashlib
import http.server
import ipaddress
import json
import os
from pathlib import Path
import shlex
import shutil
import ssl
import subprocess
import sys
import tempfile
import threading
from urllib.parse import urlsplit

from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ed25519, rsa
from cryptography.x509.oid import NameOID

import release

TOOLS = Path(__file__).resolve().parent
PLUGIN = TOOLS.parents[1] / 'src/plugins/score-plugin-library'


def run(*argv, fail=None):
    proc = subprocess.run(list(map(str, argv)), text=True, capture_output=True, timeout=45)
    if fail is None and proc.returncode == 0:
        return proc.stdout.strip()
    if fail is not None and proc.returncode != 0 and fail.lower() in proc.stderr.lower():
        return
    raise AssertionError(f'{argv}: status {proc.returncode}; expected {fail or "success"}\n{proc.stderr}\n{proc.stdout}')


def keypair(root, label):
    key = ed25519.Ed25519PrivateKey.generate()
    priv, pub = root / (label + '.key'), root / (label + '.pem')
    priv.write_bytes(key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                       serialization.NoEncryption()))
    pub.write_bytes(key.public_key().public_bytes(serialization.Encoding.PEM, serialization.PublicFormat.SubjectPublicKeyInfo))
    return key, priv, pub


def tls(root, server):
    key = rsa.generate_private_key(public_exponent=65537, key_size=2048)
    name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, 'catalog fixture')])
    now = dt.datetime.now(dt.timezone.utc)
    cert = (x509.CertificateBuilder().subject_name(name).issuer_name(name).public_key(key.public_key())
            .serial_number(x509.random_serial_number()).not_valid_before(now - dt.timedelta(hours=1))
            .not_valid_after(now + dt.timedelta(days=1)).add_extension(x509.BasicConstraints(ca=True, path_length=None), True)
            .add_extension(x509.SubjectAlternativeName([x509.IPAddress(ipaddress.ip_address('127.0.0.1'))]), False)
            .sign(key, hashes.SHA256()))
    pem, priv = root / 'loopback.pem', root / 'loopback.key'
    pem.write_bytes(cert.public_bytes(serialization.Encoding.PEM))
    priv.write_bytes(key.private_bytes(serialization.Encoding.PEM, serialization.PrivateFormat.PKCS8,
                                       serialization.NoEncryption()))
    ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
    ctx.load_cert_chain(str(pem), str(priv))
    server.socket = ctx.wrap_socket(server.socket, server_side=True)
    return pem


def test(tmp, catalog, output):
    a, akey, apub = keypair(tmp, 'a')
    _, bkey, bpub = keypair(tmp, 'b')
    _, other, _ = keypair(tmp, 'untrusted')
    cmd = [sys.executable, TOOLS / 'release.py']
    def cli(*args, **kw): return run(*cmd, *args, **kw)
    one, two, fork, rollback, pub = (tmp / s for s in ('one', 'two', 'fork', 'rollback', 'published'))
    fixture = tmp / 'input.json'
    if catalog:
        original = json.loads(catalog.read_bytes())
    else:
        original = {'schema': 1, 'items': [
            {'id': 'fieldset', 'name': 'Field recordings', 'kind': 'dataset', 'pack': 'sounds', 'members': []},
            {'id': 'closure', 'name': 'VAD – unresolved', 'kind': 'candidate', 'pack': 'models', 'blockers': ['no layout']}]}
    assert original['items']
    fixture.write_bytes(release.encode(original))
    cli('pack', fixture, one, '--key', akey, '--sequence', 1)
    clone = tmp / 'identical'
    cli('pack', fixture, clone, '--key', akey, '--sequence', 1)
    assert {p.relative_to(one): p.read_bytes() for p in one.rglob('*') if p.is_file()} == {
        p.relative_to(clone): p.read_bytes() for p in clone.rglob('*') if p.is_file()}
    cli('publish', one, pub, '--trust-key', apub)
    first = (pub / 'channel.json').read_bytes()
    original['items'][0]['name'] += ' (new revision)'
    fixture.write_bytes(release.encode(original))
    cli('pack', fixture, two, '--key', bkey, '--sequence', 2)
    cli('pack', fixture, fork, '--key', akey, '--sequence', 1)
    cli('pack', fixture, tmp / 'other', '--key', other, '--sequence', 100)
    original['items'][0]['name'] = original['items'][0]['name'].removesuffix(' (new revision)')
    fixture.write_bytes(release.encode(original))
    cli('pack', fixture, rollback, '--key', bkey, '--sequence', 3)

    hits = []
    mode = 'normal'
    class Handler(http.server.BaseHTTPRequestHandler):
        def log_message(self, *args): pass
        def do_GET(self):
            path = urlsplit(self.path).path
            hits.append((path, self.headers.get('If-None-Match')))
            if mode == 'redirect':
                self.send_response(302); self.send_header('Location', '/should-never-request'); self.end_headers(); return
            if mode == 'oversize':
                self.send_response(200); self.send_header('Content-Length', str(release.CHANNEL_MAX + 1)); self.end_headers()
                self.wfile.write(b'x' * (release.CHANNEL_MAX + 1)); return
            assert path == '/approved/channel.json' or path.startswith('/approved/objects/')
            data = (pub / path.removeprefix('/approved/')).read_bytes()
            etag = '"' + hashlib.sha256(data).hexdigest() + '"'
            if etag == self.headers.get('If-None-Match'):
                self.send_response(304); self.end_headers(); return
            self.send_response(200); self.send_header('Content-Length', str(len(data))); self.send_header('ETag', etag)
            self.end_headers(); self.wfile.write(data)

    with http.server.ThreadingHTTPServer(('127.0.0.1', 0), Handler) as server:
        ca = tls(tmp, server)
        thread = threading.Thread(target=server.serve_forever, daemon=True); thread.start()
        try:
            base = f'https://127.0.0.1:{server.server_port}/approved/'
            pins = cli('pin', apub) + ',' + cli('pin', bpub)
            flags = shlex.split(run('pkg-config', '--cflags', '--libs', 'Qt6Network', 'libcrypto'))
            binary = tmp / 'release_client'
            def build(path, public_pins):
                run(os.environ.get('CXX', 'c++'), '-std=c++20', '-O1', '-fPIC', '-DSCORE_CATALOG_OPENSSL=1',
                    '-DCATALOG_LOOPBACK_TLS_TEST=1', f'-DSCORE_CATALOG_PUBLIC_KEYS="{public_pins}"',
                    f'-DSCORE_CATALOG_HTTPS_BASE="{base}"', '-I' + str(PLUGIN), TOOLS / 'release_client.cpp',
                    PLUGIN / 'Library/Catalog/Release.cpp', *flags, '-o', path)
            build(binary, pins)
            client, online = tmp / 'client', tmp / 'online'
            client.mkdir(); online.mkdir()
            def verify(*args, **kw): return run(binary, *args, **kw)
            assert verify('check', client) == '' and not any(client.iterdir())
            path = Path(verify('import', client, pub))
            doc = json.loads(path.read_bytes())
            assert {r['id']: r for r in original['items']} == {r['id']: r for r in doc['items']}
            assert {k: v for k, v in original.items() if k != 'items'} == {k: v for k, v in doc.items() if k != 'items'}
            assert verify('check', client) == str(path)
            online_path = verify('test-https', online, ca)
            cold_requests = len(hits)
            assert cold_requests == 1 + len(list((one / 'objects').iterdir()))
            assert verify('test-https', online, ca) == online_path
            assert len(hits) == cold_requests + 1 and hits[-1][1]
            for mode, match in [('redirect', 'HTTP 302'), ('oversize', 'byte limit')]:
                before = len(hits)
                verify('test-https', online, ca, fail=match)
                assert len(hits) == before + 1 and verify('check', online) == online_path
            mode = 'normal'
            verify('import', client, fork, fail='sequence')
            verify('import', client, tmp / 'other', fail='signature')
            assert verify('check', client) == str(path)
            damaged = tmp / 'damaged'; shutil.copytree(two, damaged)
            signed = json.loads(base64.b64decode(json.loads((damaged / 'channel.json').read_bytes())['payload']))
            index_obj = damaged / 'objects' / signed['index']['sha256']
            with index_obj.open('r+b') as f: f.write(b'!!')
            verify('import', client, damaged, fail='digest')
            cli('publish', damaged, pub, '--trust-key', apub, '--trust-key', bpub, fail='digest')
            assert (pub / 'channel.json').read_bytes() == first and verify('check', client) == str(path)
            wrapper = json.loads(first); wrapper['signature'] = '00' * 64
            (damaged / 'channel.json').write_bytes(release.encode(wrapper))
            verify('import', client, damaged, fail='signature')
            for mutate in ({'minReader': 2}, {'sequence': release.MAX_SEQ + 1}, {'catalogSize': release.TOTAL_MAX + 1}):
                payload = release.encode(signed | mutate)
                (damaged / 'channel.json').write_bytes(release.encode({'payload': base64.b64encode(payload).decode(),
                                                                      'signature': a.sign(payload).hex()}))
                verify('import', client, damaged, fail='limits')
            cli('publish', two, pub, '--trust-key', apub, '--trust-key', bpub)
            retired = tmp / 'new-key-only'
            build(retired, cli('pin', bpub))
            run(retired, 'check', online, fail='signature')
            run(retired, 'import', online, one, fail='signature')
            run(retired, 'import', online, pub)
            assert run(retired, 'check', online) == verify('check', online)
            second = verify('import', client, pub)
            assert second != str(path) and verify('check', client) == second
            verify('import', client, one, fail='stale')
            cli('publish', one, pub, '--trust-key', apub, '--trust-key', bpub, fail='replay')
            assert verify('check', client) == second and path.is_file()
            cli('publish', rollback, pub, '--trust-key', bpub)
            assert verify('import', client, pub) == str(path)
            before = path.read_bytes(); path.write_bytes(before[:-1] + b'!')
            verify('check', client, fail='damaged')
            assert verify('import', client, pub) == str(path) and path.read_bytes() == before
            assert verify('check', client) == str(path)
            summary = {'items': len(doc['items']), 'sha256': hashlib.sha256(before).hexdigest(), 'catalogBytes': len(before),
                       'coldHttpsRequests': cold_requests, 'warmHttpsRequests': 1, 'oldSequence': 1, 'rollbackSequence': 3,
                       'passed': ['deterministic pack', 'verify before publish', 'native offline and HTTPS roundtrip',
                                  'conditional GET', 'redirect/oversize rejection', 'signature/key/digest rejection',
                                  'sequence fork/replay rejection', 'schema/size limits', 'overlap and retired-key rotation',
                                  'higher-sequence rollback', 'offline last-known-good', 'damaged cache repair']}
            if output:
                output.mkdir(parents=True, exist_ok=True)
                # Keep reproducible evidence and PUBLIC bytes only, never a test signing key or TLS key.
                (output / 'release-test.json').write_text(json.dumps(summary, indent=2) + '\n')
                (output / 'checked-index.json').write_bytes(before)
                shutil.copytree(pub, output / 'test-site', dirs_exist_ok=True)
                shutil.copyfile(bpub, output / 'test-signer.pem')
            print(json.dumps(summary, indent=2))
        finally:
            server.shutdown(); thread.join()


if __name__ == '__main__':
    args = argparse.ArgumentParser(description=__doc__)
    args.add_argument('--catalog', type=Path); args.add_argument('--output', type=Path)
    opts = args.parse_args()
    with tempfile.TemporaryDirectory(prefix='score-catalog-roundtrip-') as t:
        test(Path(t), opts.catalog, opts.output)
