#!/usr/bin/env python3
"""SideStore's .ipa made ready for the package manager's prefix (tools/mk-jb.sh, SIDESTORE=...).

usage: sidestore.py IPA OUT LDID
  OUT/Payload/SideStore.app is what comes of it

The widget (PlugIns) is left out: it shows how many days a signature still lasts, which says nothing here, and it
crashed at every start (2026-12-16). What is left, the application:
  - is signed anew by LDID with the entitlements it has, less get-task-allow (and two more for the application: to look
    up and open the others);
  - gets an embedded.mobileprovision: a plain property list of those same entitlements, named a placeholder and signed
    by nobody. SideStore reads its own (SideSign's ProvisioningProfile) for the team and the date it expires, and ends
    with "invalidApp" when there is none. Its reader looks for the list inside a signed message and wants something in
    front of "<?xml", which is the first line here.
"""
import datetime
import os
import plistlib
import shutil
import subprocess
import sys
import uuid
import zipfile

APP = 'Payload/SideStore.app'


def unpack(ipa, out):
    with zipfile.ZipFile(ipa) as z:
        for info in z.infolist():
            parts = info.filename.split('/')
            if parts[0] != 'Payload' or '..' in parts or '\\' in info.filename:
                continue
            path = os.path.join(out, *parts)
            if info.is_dir():
                os.makedirs(path, exist_ok=True)
                continue
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, 'wb') as f:
                f.write(z.read(info))
            os.chmod(path, 0o755 if (info.external_attr >> 16) & 0o111 else 0o644)


def prepare(bundle, ldid):
    with open(os.path.join(bundle, 'Info.plist'), 'rb') as f:
        info = plistlib.load(f)
    program = os.path.join(bundle, info['CFBundleExecutable'])
    entitlements = plistlib.loads(subprocess.run([ldid, '-e', program], check=True, capture_output=True).stdout)
    entitlements.pop('get-task-allow', None)
    # for libwillow-store.dylib: is an application installed, and opening it
    entitlements['com.apple.springboard.launchapplications'] = True
    entitlements['com.apple.private.coreservices.canmaplsdatabase'] = True
    wanted = bundle + '.entitlements'
    with open(wanted, 'wb') as f:
        plistlib.dump(entitlements, f)
    subprocess.run([ldid, '-S' + wanted, program], check=True)
    os.remove(wanted)
    os.chmod(program, 0o755)

    identifier = info['CFBundleIdentifier']
    team = entitlements.get('application-identifier', 'WILLOW0000.').split('.')[0]
    start = datetime.datetime(2026, 12, 16)
    profile = {
        'ApplicationIdentifierPrefix': [team],
        'CreationDate': start,
        'DeveloperCertificates': [],
        'Entitlements': {**entitlements, 'application-identifier': f'{team}.{identifier}'},
        'ExpirationDate': start.replace(year=start.year + 10),
        'Name': f'HackiOS Willow: local placeholder, not from Apple ({identifier})',
        'Platform': ['iOS'],
        'ProvisionedDevices': [],
        'TeamIdentifier': [team],
        'TeamName': 'HackiOS Willow (local)',
        'TimeToLive': 3650,
        'UUID': str(uuid.uuid5(uuid.NAMESPACE_DNS, identifier)).upper(),
        'Version': 1,
    }
    with open(os.path.join(bundle, 'embedded.mobileprovision'), 'wb') as f:
        f.write(b'HackiOS Willow placeholder\n' + plistlib.dumps(profile))
    print(f'sidestore.py: {identifier} {info.get("CFBundleShortVersionString")}')


def main():
    ipa, out, ldid = sys.argv[1:4]
    unpack(ipa, out)
    app = os.path.join(out, *APP.split('/'))
    shutil.rmtree(os.path.join(app, 'PlugIns'), ignore_errors=True)
    prepare(app, ldid)


if __name__ == '__main__':
    main()
