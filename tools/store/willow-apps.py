#!/usr/bin/env python3
"""willow-apps.json: a source for SideStore with free applications that have none of their own.

usage: python -I willow-apps.py OUT.json

Open-source projects only, and only packages the projects publish themselves, on their GitHub releases: no modified
copies of other people's applications, nothing decrypted, nothing that needs an Apple ID. Of each package only the list
of its files and its Info.plist are fetched (range requests), for the version and the iOS it wants; one that wants a newer
iOS than 16.5 is left out, and so is one that cannot draw on this phone (METAL). Run it again for newer versions.
"""
import datetime
import io
import json
import plistlib
import re
import subprocess
import sys
import zipfile
from concurrent.futures import ThreadPoolExecutor

IOS = (16, 5)
# The phone has no Metal, and OpenGL ES only inside the window server: a game stops with "Couldn't find matching render
# driver" (seen: DevilutionX), and whatever is made with Flutter draws through Metal alone. True once the phone has it.
METAL = False
ADDRESS = 'https://raw.githubusercontent.com/PanS4ge/hakios-willow/willow/store/willow-apps.json'
# project, package (regular expression), name, category, colour, one line about it
APPS = [
    ('ppy/osu', r'osu\.iOS\.ipa', 'osu!', 'games', 'E5659F', 'The rhythm game: tap, slide and spin to the beat.'),
    ('diasurgical/devilutionx', r'devilutionx-iOS\.ipa', 'DevilutionX', 'games', 'A02018', 'Diablo, rebuilt. Comes with nothing of the game: the free demo or your own copy is needed.'),
    ('FWGS/xash3d-fwgs', r'xash3d-fwgs-ios-arm64\.ipa', 'Xash3D FWGS', 'games', 'E07A1F', 'An engine for Half-Life and its mods. Needs your own copy of the game.'),
    ('xenios-jp/XeniOS', r'xenios_ios_iphone_ipad\.ipa', 'XeniOS', 'games', '3C8C3C', 'An Xbox 360 emulator, early days.'),
    ('session-foundation/session-ios', r'session-[\d.]+\.ipa', 'Session', 'social', '31F196', 'A private messenger without a telephone number.'),
    ('monal-im/Monal', r'Monal\.ipa', 'Monal', 'social', '1E88E5', 'A messenger for XMPP, with encryption.'),
    ('mattermost/mattermost-mobile', r'Mattermost-unsigned\.ipa', 'Mattermost', 'social', '1E325C', 'Team chat for a Mattermost server.'),
    ('RocketChat/Rocket.Chat.ReactNative', r'ios-release\.ipa', 'Rocket.Chat', 'social', 'F5455C', 'Team chat for a Rocket.Chat server.'),
    ('aeharding/voyager', r'Voyager-iOS-[\d.]+\.ipa', 'Voyager', 'social', '0A84FF', 'A client for Lemmy that looks at home on iOS.'),
    ('thunder-app/thunder', r'thunder-v[\d.+-]+\.ipa', 'Thunder', 'social', '4B6BFB', 'A client for Lemmy and PieFed.'),
    ('yattee/yattee', r'Yattee-[\d.]+-iOS\.ipa', 'Yattee', 'photo-video', 'D32F2F', 'A player for Invidious, Piped and PeerTube.'),
    ('streamyfin/streamyfin', r'streamyfin-ios\.ipa', 'Streamyfin', 'photo-video', '7B1FA2', 'Films and series from your own Jellyfin server.'),
    ('DonutWare/Fladder', r'Fladder-iOS-.*\.ipa', 'Fladder', 'photo-video', 'E57C3A', 'Another client for a Jellyfin server.'),
    ('edde746/plezy', r'plezy-ios\.ipa', 'Plezy', 'photo-video', 'E5A00D', 'A client for your own Plex or Jellyfin server.'),
    ('rasmuslos/AmpFin', r'AmpFin\.ipa', 'AmpFin', 'entertainment', '6A4BC6', 'Music from your own Jellyfin server.'),
    ('Jellify-Music/App', r'Jellify-[\d.]+\.ipa', 'Jellify', 'entertainment', '887BFF', 'Music from your own Jellyfin server, in another dress.'),
    ('advplyr/audiobookshelf-app', r'Audiobookshelf\.ipa', 'Audiobookshelf', 'entertainment', 'CD9D49', 'Audiobooks and podcasts from your own server.'),
    ('saber-notes/saber', r'Saber_v[\d.]+\.ipa', 'Saber', 'utilities', '4CAF50', 'Handwritten notes.'),
    ('LinwoodDev/Butterfly', r'linwood-butterfly-ios\.ipa', 'Butterfly', 'utilities', '2196F3', 'A whiteboard and notebook without edges.'),
    ('LinwoodDev/Flow', r'linwood-flow-ios\.ipa', 'Flow', 'lifestyle', '00897B', 'A calendar and planner that stays on the phone.'),
    ('FriesI23/mhabit', r'mhabit-unsigned\.ipa', 'Table Habit', 'lifestyle', '5C6BC0', 'Habits and how well they are kept.'),
    ('Anxcye/anx-reader', r'Anx-Reader-ios-.*\.ipa', 'Anx Reader', 'entertainment', '2F6F9F', 'A reader for e-books.'),
    ('lollipopkit/flutter_server_box', r'ServerBox_v[\d.]+.*\.ipa', 'ServerBox', 'developer', '8E1616', 'Your servers: state, SSH, files.'),
    ('Chevey339/kelivo', r'Kelivo_ios_.*\.ipa', 'Kelivo', 'utilities', '6750A4', 'A chat client for language models; your own key is needed.'),
    ('Mobile-Artificial-Intelligence/maid', r'maid\.ipa', 'Maid', 'utilities', '00639B', 'Language models that run on the phone itself.'),
    ('Lessica/TrollSpeed', r'TrollSpeed_[\d.-]+\.tipa', 'TrollSpeed', 'utilities', '2E7D32', 'The network\'s speed, always on the screen.'),
]


def curl(*args):
    return subprocess.run(['curl', '-sL', '-m', '40', *args], capture_output=True).stdout


class Far(io.RawIOBase):
    """A file on a web server, fetched in pieces as it is read."""
    PIECE = 262144

    def __init__(self, address):
        head = subprocess.run(['curl', '-sIL', '-m', '30', '-o', '-', '-w', '%{url_effective}', address],
                              capture_output=True, text=True, errors='replace').stdout
        self.size = int(re.findall(r'(?im)^content-length:\s*(\d+)', head)[-1])
        self.address, self.at, self.pieces = head.split()[-1], 0, {}

    def seekable(self):
        return True

    def readable(self):
        return True

    def tell(self):
        return self.at

    def seek(self, offset, whence=0):
        self.at = {0: 0, 1: self.at, 2: self.size}[whence] + offset
        return self.at

    def read(self, count=-1):
        count, out = self.size - self.at if count < 0 else count, b''
        while count > 0 and self.at < self.size:
            n = self.at // self.PIECE
            if n not in self.pieces:
                last = min(self.size, (n + 1) * self.PIECE) - 1
                self.pieces[n] = curl('-r', f'{n * self.PIECE}-{last}', self.address)
                if len(self.pieces[n]) != last + 1 - n * self.PIECE:
                    raise OSError('the server does not serve pieces')
            got = self.pieces[n][self.at - n * self.PIECE:][:count]
            out, self.at, count = out + got, self.at + len(got), count - len(got)
        return out


def package(project, pattern):
    """address, date of the newest release that has the package"""
    page = curl(f'https://github.com/{project}/releases').decode(errors='replace')
    for tag in list(dict.fromkeys(re.findall(r'/releases/expanded_assets/([^"]+)"', page)))[:8]:
        assets = curl(f'https://github.com/{project}/releases/expanded_assets/{tag}').decode(errors='replace')
        for href in dict.fromkeys(re.findall(r'href="(/[^"]+\.t?ipa)"', assets, re.I)):
            if re.fullmatch(pattern, href.split('/')[-1].replace('%2B', '+')):
                date = re.search(r'datetime="([^"]+)"', assets)
                return 'https://github.com' + href, date.group(1) if date else None
    raise LookupError('no package in its releases')


def icon(project, bundle):
    try:
        found = json.loads(curl(f'https://itunes.apple.com/lookup?bundleId={bundle}&country=us'))['results']
        if found:
            return found[0]['artworkUrl512']
    except (ValueError, KeyError):
        pass
    return f'https://github.com/{project.split("/")[0]}.png?size=256'


def look(entry):
    project, pattern, name, category, colour, about = entry
    try:
        address, date = package(project, pattern)
        far = Far(address)
        with zipfile.ZipFile(far) as z:
            files = z.namelist()
            plists = [n for n in files if re.fullmatch(r'(\./)?Payload/[^/]+\.app/Info\.plist', n)]
            info = plistlib.loads(z.read(plists[0]))
        least = info.get('MinimumOSVersion', '9.0')
        if tuple(int(x) for x in least.split('.')[:2]) > IOS:
            return name, f'left out: wants iOS {least}', None
        if not METAL and (category == 'games' or any('/Frameworks/Flutter.framework/' in n for n in files)):
            return name, 'left out: draws with Metal', None
        bundle, version = info['CFBundleIdentifier'], str(info.get('CFBundleShortVersionString') or info['CFBundleVersion'])
        return name, f'{bundle} {version}, iOS {least}, {far.size // 1000000} MB', {
            'name': name, 'bundleIdentifier': bundle, 'developerName': project.split('/')[0], 'subtitle': about,
            'localizedDescription': f'{about}\n\nOpen source: https://github.com/{project}', 'iconURL': icon(project, bundle),
            'tintColor': colour, 'category': category, 'screenshotURLs': [],
            'versions': [{'version': version, 'buildVersion': str(info.get('CFBundleVersion') or '1'),
                          'date': date or datetime.date.today().isoformat(), 'downloadURL': address, 'size': far.size,
                          'minOSVersion': least, 'localizedDescription': f'Version {version}.'}],
            'appPermissions': {'entitlements': [], 'privacy': {}},
        }
    except Exception as e:  # (one project that has moved must not take the others with it)
        return name, f'LEFT OUT: {type(e).__name__} {e}', None


def main():
    with ThreadPoolExecutor(6) as pool:
        found = list(pool.map(look, APPS))
    for name, text, _ in found:
        print(f'{name}: {text}', flush=True)
    apps = [app for _, _, app in found if app]
    with open(sys.argv[1], 'w', encoding='utf-8', newline='\n') as f:
        json.dump({
            'name': 'HackiOS Willow', 'identifier': 'com.willow.store', 'sourceURL': ADDRESS,
            'subtitle': 'Free, open-source applications', 'tintColor': '3F8F5F',
            'iconURL': 'https://github.com/PanS4ge.png?size=256', 'website': 'https://github.com/PanS4ge/hakios-willow',
            'description': 'Applications their own projects publish for iOS, collected for this phone. Nothing here is '
                           'modified or decrypted, and nothing needs an Apple ID.',
            'featuredApps': [a['bundleIdentifier'] for a in apps[:5]], 'apps': apps, 'news': [],
        }, f, indent=1, ensure_ascii=False)
        f.write('\n')
    print(f'{len(apps)} of {len(APPS)} applications')


if __name__ == '__main__':
    main()
