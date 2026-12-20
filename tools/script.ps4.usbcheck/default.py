# SPDX-License-Identifier: GPL-2.0-or-later
"""Run the PS4 native USB check. Never claim an interface or mount a drive."""
import os
import time

NATIVE = '/data/kodi/ntfs-native.log'
LOG = '/data/kodi/ntfs-check.log'


def request_report(xbmc):
    token = '%08d' % (int(time.monotonic() * 1000) % 100000000)
    xbmc.executebuiltin('CheckPS4USB(' + token + ')')
    monitor = xbmc.Monitor()
    for _ in range(60):
        if monitor.waitForAbort(0.2):
            return None
        try:
            with open(NATIVE, 'r', encoding='ascii') as stream:
                report = stream.read(16384)
        except (OSError, UnicodeError):
            continue
        if report.startswith('PS4 USB native 1.1 read only request=' + token + '\n') and report.endswith('DONE\n'):
            return report
    return ''


def main():
    import xbmc
    import xbmcgui
    native = request_report(xbmc)
    if native is None:
        return
    lines = ['PS4 USB check 1.1 (read only)']
    for path in ('/usb0', '/usb1', '/mnt/usb0', '/mnt/usb1'):
        try:
            with os.scandir(path) as entries:
                status = 'populated' if next(entries, None) is not None else 'empty'
        except OSError as err:
            status = 'errno=%s' % err.errno
        lines.append('%s %s' % (path, status))

    found = []
    for line in native.splitlines():
        if line.endswith(' type=NTFS'):
            found.append(line.split()[0])
    if not native:
        message = 'Brak odpowiedzi. Sprawdź wersję Kodi i ntfs-native.log.'
    elif found:
        message = 'Wykryto nagłówek NTFS na ' + ', '.join(found)
    elif ' bytes=' not in native:
        message = 'Kodi nie odczytało żadnej partycji przez API PS4.'
    else:
        message = 'Nie wykryto NTFS na odczytanych partycjach.'
    report = '\n'.join(lines + [native or 'No native response'])
    try:
        with open(LOG, 'w', encoding='utf-8') as output:
            output.write(report + '\n')
        location = LOG
    except OSError:
        xbmc.log(report, xbmc.LOGINFO)
        location = 'kodi.log'
    xbmcgui.Dialog().ok('PS4 - test USB 1.1', message + '\nRaport w ' + location)


if __name__ == '__main__':
    main()
