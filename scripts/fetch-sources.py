"""Fetch pinned research sources and export Linux archives preserving symlinks."""
import hashlib
import json
from pathlib import Path
import subprocess

ROOT = Path(__file__).resolve().parents[1]
SOURCES = [
    ('RTL8677', 'https://github.com/Frak8/RTL8677.git', '258cd6120e1789633ec2cbbc45d1a1412b4e1055'),
]


def git(repo, *args):
    return subprocess.check_output(['git', '-c', 'core.longpaths=true', '-C', str(repo), *args])


def sha_file(path):
    digest = hashlib.sha256()
    with path.open('rb') as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b''):
            digest.update(chunk)
    return digest.hexdigest()


def main():
    research = ROOT / 'research'
    research.mkdir(exist_ok=True)
    lock = {'repositories': []}
    for name, url, commit in SOURCES:
        repo = research / name
        if not repo.exists():
            subprocess.run(['git', '-c', 'core.longpaths=true', 'clone', '--no-checkout', '--depth=1', url, str(repo)], check=True)
        if subprocess.run(['git', '-C', str(repo), 'cat-file', '-e', commit], capture_output=True).returncode:
            git(repo, 'fetch', '--depth=1', 'origin', commit)
        lock['repositories'].append({'name': name, 'url': url, 'commit': commit})
    repo = research / 'RTL8677'
    exports = [
        ('sdk.tar.gz', ['rsdk-1.5.6-5281-EB-2.6.30-0.9.30.3-110915', 'RTL8676xx/src/kernel']),
        ('vendor-busybox.tar.gz', ['RTL8676xx/src/opensource/busybox/busybox-1.6.1'])]
    lock['archives'] = {}
    for name, paths in exports:
        path = research / name
        git(repo, 'archive', '--format=tar.gz', '-o', str(path), SOURCES[0][2], *paths)
        lock['archives'][name] = {'sha256': sha_file(path), 'size': path.stat().st_size}
    (research / 'source-lock.json').write_text(json.dumps(lock, indent=2) + '\n', encoding='utf-8')


if __name__ == '__main__':
    main()
