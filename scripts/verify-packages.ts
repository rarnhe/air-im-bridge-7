import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import fs from 'node:fs';
import os from 'node:os';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
import zlib from 'node:zlib';

const REPO_ROOT = path.resolve(fileURLToPath(new URL('..', import.meta.url)));
const DIST_DIR = path.join(REPO_ROOT, 'dist');
const IPA_PATH = path.join(DIST_DIR, 'IMBridge.ipa');
const DEB_PATH = path.join(DIST_DIR, 'com.local.imbridge_1.0.0_iphoneos-arm.deb');
const INSTALL_SCRIPT_PATH = path.join(DIST_DIR, 'install-ipa-deb.ts');

const MH_MAGIC_64 = 0xfeedfacf;
const CPU_TYPE_ARM64 = 0x0100000c;
const MH_EXECUTE = 0x2;
const MH_DYLIB = 0x6;
const MH_BUNDLE = 0x8;
const LC_VERSION_MIN_IPHONEOS = 0x25;
const LC_BUILD_VERSION = 0x32;

const EXPECTED_ICONS: Record<string, [number, number]> = {
  'Icon-76@2x.png': [152, 152],
  'Icon-76.png': [76, 76],
  'Icon-60@2x.png': [120, 120],
  'Icon-Small-40@2x.png': [80, 80],
  'Icon-Small-40.png': [40, 40],
  'Icon-On-76@2x.png': [152, 152],
  'Icon-On-76.png': [76, 76],
  'Icon-On-60@2x.png': [120, 120],
  'Icon-On-Small-40@2x.png': [80, 80],
  'Icon-On-Small-40.png': [40, 40]
};

type PlistValue = string | number | boolean | Buffer | Date | PlistValue[] | { [key: string]: PlistValue };

function decodeXmlEntities(text: string): string {
  return text
    .replace(/&lt;/g, '<')
    .replace(/&gt;/g, '>')
    .replace(/&quot;/g, '"')
    .replace(/&apos;/g, "'")
    .replace(/&#x([0-9a-fA-F]+);/g, (_m, hex: string) => String.fromCodePoint(Number.parseInt(hex, 16)))
    .replace(/&#([0-9]+);/g, (_m, dec: string) => String.fromCodePoint(Number.parseInt(dec, 10)))
    .replace(/&amp;/g, '&');
}

function parsePlistXml(xmlInput: string): PlistValue {
  const xml = xmlInput
    .replace(/<\?[\s\S]*?\?>/g, '')
    .replace(/<!DOCTYPE[\s\S]*?>/gi, '')
    .replace(/<!--[\s\S]*?-->/g, '');

  let pos = 0;

  function skipWs(): void {
    while (pos < xml.length && /\s/.test(xml[pos])) {
      pos++;
    }
  }

  function readTag(): { name: string; selfClosing: boolean; closing: boolean } {
    skipWs();
    assert.equal(xml[pos], '<', `Expected '<' at offset ${pos}`);
    const end = xml.indexOf('>', pos);
    assert.ok(end !== -1, `Unterminated XML tag at offset ${pos}`);
    const inside = xml.slice(pos + 1, end).trim();
    pos = end + 1;

    if (inside.startsWith('/')) {
      return { name: inside.slice(1).trim().split(/\s+/)[0], selfClosing: false, closing: true };
    }
    const selfClosing = inside.endsWith('/');
    const body = selfClosing ? inside.slice(0, -1).trim() : inside;
    const name = body.split(/\s+/)[0];
    return { name, selfClosing, closing: false };
  }

  function readTextUntilClose(tagName: string): string {
    const closeMarker = `</${tagName}>`;
    const end = xml.indexOf(closeMarker, pos);
    assert.ok(end !== -1, `Missing closing </${tagName}> tag`);
    const raw = xml.slice(pos, end);
    pos = end + closeMarker.length;
    return decodeXmlEntities(raw);
  }

  function parseValue(): PlistValue {
    const tag = readTag();
    assert.ok(!tag.closing, `Unexpected closing </${tag.name}>`);

    switch (tag.name) {
      case 'true':
        if (!tag.selfClosing) {
          readTextUntilClose('true');
        }
        return true;
      case 'false':
        if (!tag.selfClosing) {
          readTextUntilClose('false');
        }
        return false;
      case 'string':
        return tag.selfClosing ? '' : readTextUntilClose('string');
      case 'integer': {
        const text = tag.selfClosing ? '0' : readTextUntilClose('integer').trim();
        const val = Number.parseInt(text, 10);
        assert.ok(Number.isFinite(val), `Invalid plist integer: ${text}`);
        return val;
      }
      case 'real': {
        const text = tag.selfClosing ? '0' : readTextUntilClose('real').trim();
        const val = Number.parseFloat(text);
        assert.ok(Number.isFinite(val), `Invalid plist real: ${text}`);
        return val;
      }
      case 'data': {
        const b64 = tag.selfClosing ? '' : readTextUntilClose('data').replace(/\s+/g, '');
        return Buffer.from(b64, 'base64');
      }
      case 'date': {
        const text = tag.selfClosing ? '' : readTextUntilClose('date').trim();
        return new Date(text);
      }
      case 'array': {
        if (tag.selfClosing) {
          return [];
        }
        const items: PlistValue[] = [];
        while (true) {
          skipWs();
          if (xml.startsWith('</array>', pos)) {
            pos += '</array>'.length;
            return items;
          }
          items.push(parseValue());
        }
      }
      case 'dict': {
        if (tag.selfClosing) {
          return {};
        }
        const obj: { [key: string]: PlistValue } = {};
        while (true) {
          skipWs();
          if (xml.startsWith('</dict>', pos)) {
            pos += '</dict>'.length;
            return obj;
          }
          const keyTag = readTag();
          assert.ok(!keyTag.closing && keyTag.name === 'key', `Expected <key> inside <dict>, got <${keyTag.name}>`);
          const key = keyTag.selfClosing ? '' : readTextUntilClose('key');
          obj[key] = parseValue();
        }
      }
      default:
        throw new Error(`Unsupported plist XML element <${tag.name}>`);
    }
  }

  const rootTag = readTag();
  assert.ok(!rootTag.closing && rootTag.name === 'plist', `Expected <plist> root element, got <${rootTag.name}>`);
  if (rootTag.selfClosing) {
    return {};
  }
  const value = parseValue();
  const closeRoot = readTag();
  assert.ok(closeRoot.closing && closeRoot.name === 'plist', `Expected </plist>, got <${closeRoot.name}>`);
  return value;
}

function asDict(val: PlistValue, label: string): { [key: string]: PlistValue } {
  assert.ok(val !== null && typeof val === 'object' && !Array.isArray(val) && !Buffer.isBuffer(val) && !(val instanceof Date), `${label}: expected plist dict`);
  return val;
}

interface ZipEntry {
  name: string;
  compressionMethod: number;
  crc32: number;
  compressedSize: number;
  uncompressedSize: number;
  localHeaderOffset: number;
}

function parseZipCentralDirectory(zipBuf: Buffer): Map<string, ZipEntry> {
  assert.ok(zipBuf.length >= 22, 'ZIP file too small for EOCD');
  const minOffset = Math.max(0, zipBuf.length - 65557);
  let eocdOffset = -1;
  for (let i = zipBuf.length - 22; i >= minOffset; i--) {
    if (zipBuf.readUInt32LE(i) === 0x06054b50) {
      const commentLen = zipBuf.readUInt16LE(i + 20);
      if (i + 22 + commentLen === zipBuf.length) {
        eocdOffset = i;
        break;
      }
    }
  }
  assert.ok(eocdOffset !== -1, 'Invalid ZIP: EOCD signature (0x06054b50) not found');

  const diskNumber = zipBuf.readUInt16LE(eocdOffset + 4);
  const cdDisk = zipBuf.readUInt16LE(eocdOffset + 6);
  const entryCount = zipBuf.readUInt16LE(eocdOffset + 10);
  const cdSize = zipBuf.readUInt32LE(eocdOffset + 12);
  const cdOffset = zipBuf.readUInt32LE(eocdOffset + 16);

  assert.equal(diskNumber, 0, 'Multi-disk ZIP archives are not supported');
  assert.equal(cdDisk, 0, 'Multi-disk ZIP archives are not supported');
  assert.ok(cdOffset + cdSize <= eocdOffset, 'ZIP Central Directory bounds exceed archive');

  const entries = new Map<string, ZipEntry>();
  let cursor = cdOffset;
  for (let idx = 0; idx < entryCount; idx++) {
    assert.ok(cursor + 46 <= cdOffset + cdSize, `Truncated ZIP central directory header at index ${idx}`);
    const sig = zipBuf.readUInt32LE(cursor);
    assert.equal(sig, 0x02014b50, `Invalid Central Directory signature at offset ${cursor}`);

    const compressionMethod = zipBuf.readUInt16LE(cursor + 10);
    const crc32 = zipBuf.readUInt32LE(cursor + 16);
    const compressedSize = zipBuf.readUInt32LE(cursor + 20);
    const uncompressedSize = zipBuf.readUInt32LE(cursor + 24);
    const nameLen = zipBuf.readUInt16LE(cursor + 28);
    const extraLen = zipBuf.readUInt16LE(cursor + 30);
    const commentLen = zipBuf.readUInt16LE(cursor + 32);
    const localHeaderOffset = zipBuf.readUInt32LE(cursor + 42);

    const nameEnd = cursor + 46 + nameLen;
    assert.ok(nameEnd + extraLen + commentLen <= cdOffset + cdSize, `Truncated ZIP entry metadata at ${cursor}`);
    const name = zipBuf.subarray(cursor + 46, nameEnd).toString('utf8');
    entries.set(name, {
      name,
      compressionMethod,
      crc32,
      compressedSize,
      uncompressedSize,
      localHeaderOffset
    });
    cursor = nameEnd + extraLen + commentLen;
  }

  return entries;
}

function readZipEntryBuffer(zipBuf: Buffer, entries: Map<string, ZipEntry>, entryName: string): Buffer {
  const entry = entries.get(entryName);
  assert.ok(entry !== undefined, `Missing ZIP entry: ${entryName}`);

  const lh = entry.localHeaderOffset;
  assert.ok(lh + 30 <= zipBuf.length, `Truncated local file header for ${entryName}`);
  assert.equal(zipBuf.readUInt32LE(lh), 0x04034b50, `Invalid local file header signature for ${entryName}`);

  const lhNameLen = zipBuf.readUInt16LE(lh + 26);
  const lhExtraLen = zipBuf.readUInt16LE(lh + 28);
  const dataStart = lh + 30 + lhNameLen + lhExtraLen;
  const dataEnd = dataStart + entry.compressedSize;
  assert.ok(dataEnd <= zipBuf.length, `Truncated compressed data for ${entryName}`);

  const compressed = zipBuf.subarray(dataStart, dataEnd);
  let out: Buffer;
  if (entry.compressionMethod === 0) {
    out = Buffer.from(compressed);
  } else if (entry.compressionMethod === 8) {
    out = zlib.inflateRawSync(compressed);
  } else {
    throw new Error(`Unsupported ZIP compression method ${entry.compressionMethod} for ${entryName}`);
  }

  assert.equal(
    out.length,
    entry.uncompressedSize,
    `Uncompressed size mismatch for ${entryName}: expected ${entry.uncompressedSize}, got ${out.length}`
  );
  return out;
}

function parsePngDimensions(data: Buffer): [number, number] {
  const pngSig = Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]);
  assert.ok(data.length >= 24 && data.subarray(0, 8).equals(pngSig), 'Invalid PNG signature');
  const chunkLen = data.readUInt32BE(8);
  const chunkType = data.subarray(12, 16).toString('ascii');
  assert.ok(chunkType === 'IHDR' && chunkLen >= 13, 'Missing PNG IHDR chunk');
  const width = data.readUInt32BE(16);
  const height = data.readUInt32BE(20);
  return [width, height];
}

function verifyArm64MachoBuffer(data: Buffer, expectedFiletypes: number[], label: string): void {
  assert.ok(data.length >= 32, `Binary too small for ${label}`);

  const magic = data.readUInt32LE(0);
  const cputype = data.readUInt32LE(4);
  const filetype = data.readUInt32LE(12);
  const ncmds = data.readUInt32LE(16);

  assert.equal(magic, MH_MAGIC_64, `${label}: expected MH_MAGIC_64 (0xFEEDFACF), got 0x${magic.toString(16).toUpperCase()}`);
  assert.equal(cputype, CPU_TYPE_ARM64, `${label}: expected CPU_TYPE_ARM64 (0x0100000C), got 0x${cputype.toString(16).toUpperCase()}`);
  assert.ok(
    expectedFiletypes.includes(filetype),
    `${label}: unexpected Mach-O filetype 0x${filetype.toString(16).toUpperCase()}, expected one of ${expectedFiletypes.map((t) => `0x${t.toString(16)}`).join(', ')}`
  );

  let offset = 32;
  let minIosVersion: number | null = null;
  for (let i = 0; i < ncmds; i++) {
    if (offset + 8 > data.length) {
      break;
    }
    const cmd = data.readUInt32LE(offset);
    const cmdsize = data.readUInt32LE(offset + 4);
    assert.ok(cmdsize >= 8, `${label}: invalid Mach-O load command size ${cmdsize}`);
    if (cmd === LC_VERSION_MIN_IPHONEOS && cmdsize >= 16) {
      minIosVersion = data.readUInt32LE(offset + 8);
    } else if (cmd === LC_BUILD_VERSION && cmdsize >= 24) {
      minIosVersion = data.readUInt32LE(offset + 12);
    }
    offset += cmdsize;
  }

  assert.ok(minIosVersion !== null, `${label}: missing iOS min version load command`);
  const major = (minIosVersion >>> 16) & 0xffff;
  const minor = (minIosVersion >>> 8) & 0xff;
  assert.ok(major === 7 && minor === 0, `${label}: expected deployment target iOS 7.0, got ${major}.${minor}`);
  console.log(`  [OK] ${label}: 64-bit Mach-O arm64 (filetype=0x${filetype.toString(16).toUpperCase()}, minOS=${major}.${minor})`);
}

function verifyIpa(): void {
  console.log(`==> Verifying IPA: ${IPA_PATH}`);
  assert.ok(fs.existsSync(IPA_PATH) && fs.statSync(IPA_PATH).isFile(), `IPA not found at ${IPA_PATH}`);

  const zipBuf = fs.readFileSync(IPA_PATH);
  const entries = parseZipCentralDirectory(zipBuf);

  const hasAppPrefix = Array.from(entries.keys()).some((name) => name.startsWith('Payload/IMBridge.app/'));
  assert.ok(hasAppPrefix, 'Payload/IMBridge.app directory missing inside IPA');

  const exeBuf = readZipEntryBuffer(zipBuf, entries, 'Payload/IMBridge.app/IMBridge');
  verifyArm64MachoBuffer(exeBuf, [MH_EXECUTE], 'IMBridge.app/IMBridge');

  const infoBuf = readZipEntryBuffer(zipBuf, entries, 'Payload/IMBridge.app/Info.plist');
  const info = asDict(parsePlistXml(infoBuf.toString('utf8')), 'Payload/IMBridge.app/Info.plist');
  assert.equal(info.CFBundleIdentifier, 'com.local.imbridge');
  assert.equal(info.CFBundleExecutable, 'IMBridge');
  assert.equal(info.CFBundleName, 'IMBridge');
  assert.equal(info.CFBundleDisplayName, 'IM Bridge');
  assert.equal(info.MinimumOSVersion, '7.0');
  assert.equal(info.UIApplicationExitsOnSuspend, true);

  for (const [iconName, expectedDim] of Object.entries(EXPECTED_ICONS)) {
    const iconBuf = readZipEntryBuffer(zipBuf, entries, `Payload/IMBridge.app/${iconName}`);
    const dims = parsePngDimensions(iconBuf);
    assert.deepEqual(dims, expectedDim, `${iconName}: expected ${expectedDim.join('x')}, got ${dims.join('x')}`);
  }

  console.log(`  [OK] IPA ZIP structure, Info.plist, and all ${Object.keys(EXPECTED_ICONS).length} icons verified.`);
}

function toWslPath(winPath: string, env: NodeJS.ProcessEnv): string {
  const resolved = path.win32.resolve(winPath);
  const driveMatch = /^([a-zA-Z]):\\(.*)$/.exec(resolved);
  if (driveMatch) {
    const drive = driveMatch[1].toLowerCase();
    const rest = driveMatch[2].replace(/\\/g, '/');
    return rest ? `/mnt/${drive}/${rest}` : `/mnt/${drive}`;
  }
  const probe = spawnSync('wsl.exe', ['--exec', 'wslpath', '-a', '-u', resolved], {
    encoding: 'utf8',
    env
  });
  if (probe.status === 0 && probe.stdout.trim()) {
    return probe.stdout.trim();
  }
  throw new Error(`Cannot translate Windows path to WSL path: ${resolved}`);
}

function runCommand(cmd: string, args: string[], env: NodeJS.ProcessEnv, input?: string): string {
  const res = spawnSync(cmd, args, {
    encoding: 'utf8',
    env,
    input,
    maxBuffer: 32 * 1024 * 1024
  });
  if (res.error) {
    throw res.error;
  }
  if (res.status !== 0) {
    throw new Error(`Command failed (${cmd} ${args.join(' ')}): ${res.stderr || res.stdout}`);
  }
  return res.stdout ?? '';
}

function parseTarListingModes(listing: string): Map<string, string> {
  const modes = new Map<string, string>();
  for (const rawLine of listing.split(/\r?\n/)) {
    const line = rawLine.trim();
    if (!line) {
      continue;
    }
    // Format: -rwxr-xr-x root/root 12345 2026-12-25 10:00 ./path/to/file
    const parts = line.split(/\s+/);
    if (parts.length < 6) {
      continue;
    }
    const modeStr = parts[0];
    const entryPath = parts.slice(5).join(' ').replace(/^\.\//, './');
    modes.set(entryPath, modeStr);
  }
  return modes;
}

function assertArchiveMode(modes: Map<string, string>, entryPath: string, expectedMode: string): void {
  const normalized = entryPath.startsWith('./') ? entryPath : `./${entryPath}`;
  const actual = modes.get(normalized) ?? modes.get(normalized.slice(2));
  assert.ok(actual !== undefined, `Missing entry in DEB tar listing: ${normalized}`);
  assert.equal(actual, expectedMode, `${normalized}: expected mode ${expectedMode}, got ${actual}`);
}

function verifyDeb(): void {
  console.log(`==> Verifying DEB: ${DEB_PATH}`);
  assert.ok(fs.existsSync(DEB_PATH) && fs.statSync(DEB_PATH).isFile(), `DEB not found at ${DEB_PATH}`);

  const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), 'verify_deb_'));
  try {
    const ctrlDir = path.join(tmpDir, 'DEBIAN');
    const dataDir = path.join(tmpDir, 'data');
    fs.mkdirSync(ctrlDir, { recursive: true });
    fs.mkdirSync(dataDir, { recursive: true });

    let ctrlListing = '';
    let dataListing = '';
    const isWin = process.platform === 'win32';
    const env: NodeJS.ProcessEnv = isWin ? { ...process.env, WSL_UTF8: '1' } : process.env;

    if (isWin) {
      const wslDeb = toWslPath(DEB_PATH, env);
      const wslCtrl = toWslPath(ctrlDir, env);
      const wslData = toWslPath(dataDir, env);
      const inspectScript = [
        'set -euo pipefail',
        'DEB_PATH="$1"',
        'CTRL_DIR="$2"',
        'DATA_DIR="$3"',
        'dpkg-deb -e "$DEB_PATH" "$CTRL_DIR"',
        'dpkg-deb -x "$DEB_PATH" "$DATA_DIR"',
        'echo "===CTRL_TAR==="',
        'dpkg-deb --ctrl-tarfile "$DEB_PATH" | tar -tv',
        'echo "===DATA_TAR==="',
        'dpkg-deb -c "$DEB_PATH"'
      ].join('\n') + '\n';
      const out = runCommand('wsl.exe', ['--exec', 'bash', '-s', '--', wslDeb, wslCtrl, wslData], env, inspectScript);
      const ctrlMarker = '===CTRL_TAR===';
      const dataMarker = '===DATA_TAR===';
      const ctrlIdx = out.indexOf(ctrlMarker);
      const dataIdx = out.indexOf(dataMarker);
      assert.ok(ctrlIdx !== -1 && dataIdx !== -1, 'Unexpected WSL dpkg-deb output format');
      ctrlListing = out.slice(ctrlIdx + ctrlMarker.length, dataIdx);
      dataListing = out.slice(dataIdx + dataMarker.length);
    } else {
      runCommand('dpkg-deb', ['-e', DEB_PATH, ctrlDir], env);
      runCommand('dpkg-deb', ['-x', DEB_PATH, dataDir], env);
      ctrlListing = runCommand('bash', ['-lc', 'dpkg-deb --ctrl-tarfile "$1" | tar -tv', '--', DEB_PATH], env);
      dataListing = runCommand('dpkg-deb', ['-c', DEB_PATH], env);
    }

    const ctrlModes = parseTarListingModes(ctrlListing);
    assertArchiveMode(ctrlModes, './control', '-rw-r--r--');
    assertArchiveMode(ctrlModes, './postinst', '-rwxr-xr-x');
    assertArchiveMode(ctrlModes, './prerm', '-rwxr-xr-x');

    const controlFile = path.join(ctrlDir, 'control');
    const postinstFile = path.join(ctrlDir, 'postinst');
    const prermFile = path.join(ctrlDir, 'prerm');
    assert.ok(fs.existsSync(controlFile), 'DEBIAN/control missing in DEB');
    assert.ok(fs.existsSync(postinstFile), 'DEBIAN/postinst missing in DEB');
    assert.ok(fs.existsSync(prermFile), 'DEBIAN/prerm missing in DEB');

    const ctrlText = fs.readFileSync(controlFile, 'utf8');
    assert.ok(ctrlText.includes('Package: com.local.imbridge'), 'DEBIAN/control missing Package: com.local.imbridge');
    assert.ok(ctrlText.includes('Architecture: iphoneos-arm'), 'DEBIAN/control missing Architecture');
    assert.ok(ctrlText.includes('Depends: mobilesubstrate'), 'DEBIAN/control missing Depends');
    assert.ok(ctrlText.includes('Conflicts: com.local.imagentbridge'), 'DEBIAN/control missing Conflicts: com.local.imagentbridge');
    assert.ok(ctrlText.includes('Replaces: com.local.imagentbridge'), 'DEBIAN/control missing Replaces: com.local.imagentbridge');

    const postinstText = fs.readFileSync(postinstFile, 'utf8');
    assert.ok(postinstText.startsWith('#!/bin/sh'), 'DEBIAN/postinst must start with #!/bin/sh');
    assert.ok(postinstText.includes('export PATH="/usr/sbin:/usr/bin:/sbin:/bin:$PATH"'), 'DEBIAN/postinst missing explicit PATH');
    assert.ok(!postinstText.includes('/bin/launchctl'), 'DEBIAN/postinst must not hardcode /bin/launchctl');
    assert.ok(postinstText.includes('com.local.messagebulletindaemon.plist'), 'DEBIAN/postinst missing legacy LaunchDaemon cleanup');
    assert.ok(postinstText.includes('message_bulletin_daemon'), 'DEBIAN/postinst missing legacy daemon cleanup');
    assert.ok(postinstText.includes('ImagentTweak.dylib'), 'DEBIAN/postinst missing legacy ImagentTweak cleanup');
    assert.ok(postinstText.includes('ImagentMessage.dylib'), 'DEBIAN/postinst missing legacy ImagentMessage cleanup');
    assert.ok(postinstText.includes('MessageBulletin.bundle'), 'DEBIAN/postinst missing legacy MessageBulletin.bundle cleanup');
    assert.ok(postinstText.includes('/var/mobile/MessageBridge/.state'), 'DEBIAN/postinst missing legacy .state migration');
    assert.ok(postinstText.includes('rm -rf /var/mobile/MessageBridge'), 'DEBIAN/postinst missing legacy MessageBridge dir cleanup');
    assert.ok(postinstText.includes('/var/mobile/Library/IMBridge/state'), 'DEBIAN/postinst missing /var/mobile/Library/IMBridge/state initialization');
    assert.ok(postinstText.includes('/var/mobile/Library/IMBridge/banner.plist'), 'DEBIAN/postinst missing /var/mobile/Library/IMBridge/banner.plist initialization');
    assert.ok(postinstText.includes('banner.plist.bak'), 'DEBIAN/postinst missing legacy banner.plist.bak backup migration');
    assert.ok(postinstText.includes('<key>banner</key>'), 'DEBIAN/postinst missing banner.plist <key>banner</key>');
    assert.ok(postinstText.includes('<key>top_offset_ratio</key>'), 'DEBIAN/postinst missing banner.plist <key>top_offset_ratio</key>');
    assert.ok(postinstText.includes('<key>show_title</key>'), 'DEBIAN/postinst missing banner.plist <key>show_title</key>');
    assert.ok(postinstText.includes('<key>font_size</key>'), 'DEBIAN/postinst missing banner.plist <key>font_size</key>');
    assert.ok(postinstText.includes('<key>apps</key>'), 'DEBIAN/postinst missing banner.plist <key>apps</key>');
    assert.ok(postinstText.includes('<key>com.apple.MobileSMS</key>'), 'DEBIAN/postinst missing banner.plist com.apple.MobileSMS dict');
    assert.ok(postinstText.includes('<key>com.apple.mobileslideshow</key>'), 'DEBIAN/postinst missing banner.plist com.apple.mobileslideshow dict');
    assert.ok(postinstText.includes('<false/>'), 'DEBIAN/postinst missing banner.plist <false/> boolean');
    assert.ok(postinstText.includes('<true/>'), 'DEBIAN/postinst missing banner.plist <true/> boolean');
    assert.ok(!postinstText.includes('<key>title</key>'), 'DEBIAN/postinst must not emit legacy <key>title</key>');
    assert.ok(!postinstText.includes('<key>top_offset</key>'), 'DEBIAN/postinst must not emit legacy <key>top_offset</key>');
    assert.ok(!postinstText.includes('<bool>'), 'DEBIAN/postinst must not emit invalid <bool> plist tag');
    const plistMatch = /<<'PLIST_EOF'\r?\n([\s\S]*?)\r?\nPLIST_EOF/.exec(postinstText);
    assert.ok(plistMatch, 'DEBIAN/postinst missing PLIST_EOF heredoc');
    const defaultBannerPlist = asDict(parsePlistXml(plistMatch[1]), 'postinst banner.plist');
    const defaultBanner = asDict(defaultBannerPlist.banner, 'postinst banner.plist banner');
    assert.equal(defaultBanner.top_offset_ratio, 0.9);
    assert.equal(defaultBanner.show_title, false);
    assert.equal(defaultBanner.font_size, 15.0);
    const defaultApps = asDict(defaultBannerPlist.apps, 'postinst banner.plist apps');
    assert.equal(asDict(defaultApps['com.apple.MobileSMS'], 'MobileSMS override').show_title, true);
    assert.equal(asDict(defaultApps['com.apple.mobileslideshow'], 'mobileslideshow override').font_size, 5.0);
    assert.ok(postinstText.includes('/var/mobile/Library/IMBridge/banner.json'), 'DEBIAN/postinst missing /var/mobile/Library/IMBridge/banner.json initialization');
    const jsonMatch = /<<'JSON_EOF'\r?\n([\s\S]*?)\r?\nJSON_EOF/.exec(postinstText);
    assert.ok(jsonMatch, 'DEBIAN/postinst missing JSON_EOF heredoc');
    const defaultBannerJson = JSON.parse(jsonMatch[1]) as {
      banner?: { top_offset_ratio?: number; show_title?: boolean; font_size?: number };
      apps?: Record<string, { show_title?: boolean; font_size?: number }>;
    };
    assert.equal(defaultBannerJson.banner?.top_offset_ratio, 0.9);
    assert.equal(defaultBannerJson.banner?.show_title, false);
    assert.equal(defaultBannerJson.banner?.font_size, 15.0);
    assert.equal(defaultBannerJson.apps?.['com.apple.MobileSMS']?.show_title, true);
    assert.equal(defaultBannerJson.apps?.['com.apple.mobileslideshow']?.font_size, 5);
    assert.ok(
      postinstText.includes('chmod 0644 /var/mobile/Library/IMBridge/state /var/mobile/Library/IMBridge/banner.plist /var/mobile/Library/IMBridge/banner.json'),
      'DEBIAN/postinst missing 0644 permission for banner.plist and banner.json'
    );
    assert.ok(postinstText.includes('chown root:wheel'), 'DEBIAN/postinst missing chown root:wheel');
    assert.ok(postinstText.includes('chown -R root:wheel /System/Library/BulletinBoardPlugins/IMBridgeBulletin.bundle'), 'DEBIAN/postinst missing bundle chown root:wheel');
    assert.ok(postinstText.includes('launchctl load -w /Library/LaunchDaemons/com.local.imbridged.plist'), 'DEBIAN/postinst missing LaunchDaemon load');
    assert.ok(postinstText.includes('killall -9 imagent'), 'DEBIAN/postinst missing imagent restart');
    assert.ok(postinstText.includes('killall -9 MobileSMS'), 'DEBIAN/postinst missing MobileSMS restart');
    assert.ok(postinstText.includes('killall -9 SpringBoard'), 'DEBIAN/postinst missing SpringBoard restart');

    const prermText = fs.readFileSync(prermFile, 'utf8');
    assert.ok(prermText.startsWith('#!/bin/sh'), 'DEBIAN/prerm must start with #!/bin/sh');
    assert.ok(prermText.includes('export PATH="/usr/sbin:/usr/bin:/sbin:/bin:$PATH"'), 'DEBIAN/prerm missing explicit PATH');
    assert.ok(!prermText.includes('/bin/launchctl'), 'DEBIAN/prerm must not hardcode /bin/launchctl');
    assert.ok(prermText.includes('launchctl unload /Library/LaunchDaemons/com.local.imbridged.plist'), 'DEBIAN/prerm missing LaunchDaemon unload');

    const dataModes = parseTarListingModes(dataListing);
    assertArchiveMode(dataModes, './Library/MobileSubstrate/DynamicLibraries/IMBridgeIM.dylib', '-rwxr-xr-x');
    assertArchiveMode(dataModes, './Library/MobileSubstrate/DynamicLibraries/IMBridgeIM.plist', '-rw-r--r--');
    assertArchiveMode(dataModes, './Library/MobileSubstrate/DynamicLibraries/IMBridgeSpringBoard.dylib', '-rwxr-xr-x');
    assertArchiveMode(dataModes, './Library/MobileSubstrate/DynamicLibraries/IMBridgeSpringBoard.plist', '-rw-r--r--');
    assertArchiveMode(dataModes, './System/Library/BulletinBoardPlugins/IMBridgeBulletin.bundle/IMBridgeBulletin', '-rwxr-xr-x');
    assertArchiveMode(dataModes, './System/Library/BulletinBoardPlugins/IMBridgeBulletin.bundle/Info.plist', '-rw-r--r--');
    assertArchiveMode(dataModes, './usr/local/bin/imbridged', '-rwxr-xr-x');
    assertArchiveMode(dataModes, './Library/LaunchDaemons/com.local.imbridged.plist', '-rw-r--r--');

    const msgDylib = path.join(dataDir, 'Library', 'MobileSubstrate', 'DynamicLibraries', 'IMBridgeIM.dylib');
    const msgPlist = path.join(dataDir, 'Library', 'MobileSubstrate', 'DynamicLibraries', 'IMBridgeIM.plist');
    const tweakDylib = path.join(dataDir, 'Library', 'MobileSubstrate', 'DynamicLibraries', 'IMBridgeSpringBoard.dylib');
    const tweakPlist = path.join(dataDir, 'Library', 'MobileSubstrate', 'DynamicLibraries', 'IMBridgeSpringBoard.plist');
    const bbBin = path.join(dataDir, 'System', 'Library', 'BulletinBoardPlugins', 'IMBridgeBulletin.bundle', 'IMBridgeBulletin');
    const bbPlist = path.join(dataDir, 'System', 'Library', 'BulletinBoardPlugins', 'IMBridgeBulletin.bundle', 'Info.plist');
    const daemonBin = path.join(dataDir, 'usr', 'local', 'bin', 'imbridged');
    const ldPlist = path.join(dataDir, 'Library', 'LaunchDaemons', 'com.local.imbridged.plist');

    verifyArm64MachoBuffer(fs.readFileSync(msgDylib), [MH_DYLIB], 'IMBridgeIM.dylib');
    verifyArm64MachoBuffer(fs.readFileSync(tweakDylib), [MH_DYLIB], 'IMBridgeSpringBoard.dylib');
    verifyArm64MachoBuffer(fs.readFileSync(bbBin), [MH_BUNDLE, MH_DYLIB], 'IMBridgeBulletin.bundle/IMBridgeBulletin');
    verifyArm64MachoBuffer(fs.readFileSync(daemonBin), [MH_EXECUTE], 'usr/local/bin/imbridged');

    const mp = asDict(parsePlistXml(fs.readFileSync(msgPlist, 'utf8')), 'IMBridgeIM.plist');
    const mpFilter = asDict(mp.Filter, 'IMBridgeIM.plist Filter');
    assert.ok(Array.isArray(mpFilter.Executables) && mpFilter.Executables.includes('MobileSMS'));
    assert.ok(Array.isArray(mpFilter.Executables) && mpFilter.Executables.includes('imagent'));

    const tp = asDict(parsePlistXml(fs.readFileSync(tweakPlist, 'utf8')), 'IMBridgeSpringBoard.plist');
    const tpFilter = asDict(tp.Filter, 'IMBridgeSpringBoard.plist Filter');
    assert.ok(Array.isArray(tpFilter.Bundles) && tpFilter.Bundles.includes('com.apple.springboard'));

    const bp = asDict(parsePlistXml(fs.readFileSync(bbPlist, 'utf8')), 'IMBridgeBulletin.bundle/Info.plist');
    assert.equal(bp.CFBundleIdentifier, 'com.local.imbridge.bulletin');
    assert.equal(bp.NSPrincipalClass, 'IMBridgeBulletinDataProvider');

    const lp = asDict(parsePlistXml(fs.readFileSync(ldPlist, 'utf8')), 'com.local.imbridged.plist');
    assert.equal(lp.Label, 'com.local.imbridged');
    assert.deepEqual(lp.ProgramArguments, ['/usr/local/bin/imbridged']);
    assert.equal(lp.RunAtLoad, true);
    assert.equal(lp.KeepAlive, true);

    console.log('  [OK] DEB DEBIAN/{control,postinst,prerm}, paths, permissions, plists, and all 4 arm64 Mach-O binaries verified.');
  } finally {
    fs.rmSync(tmpDir, { recursive: true, force: true });
  }
}

function verifyFlatWorkspace(): void {
  const srcDir = path.join(REPO_ROOT, 'src');
  const nested: string[] = [];
  for (const entry of fs.readdirSync(srcDir, { withFileTypes: true })) {
    if (!entry.isDirectory()) {
      continue;
    }
    const subDir = path.join(srcDir, entry.name);
    const walk = (dir: string, relBase: string): void => {
      for (const child of fs.readdirSync(dir, { withFileTypes: true })) {
        if (child.isDirectory()) {
          const rel = path.join('src', relBase, child.name);
          nested.push(rel);
          walk(path.join(dir, child.name), path.join(relBase, child.name));
        }
      }
    };
    walk(subDir, entry.name);
  }
  assert.equal(nested.length, 0, `Workspace src/ polluted with nested directories: ${nested.join(', ')}`);
  console.log('  [OK] Workspace src/ remains strictly flat (zero mindepth-2 directories).');
}

function verifyDistInstaller(): void {
  assert.ok(fs.existsSync(DIST_DIR) && fs.statSync(DIST_DIR).isDirectory(), `Missing dist directory: ${DIST_DIR}`);
  const allowedSubdirs = new Set(['libimobiledevice.1.2.1-r1122-win-x64']);
  const unexpectedSubdirs = fs
    .readdirSync(DIST_DIR, { withFileTypes: true })
    .filter((d) => d.isDirectory() && !allowedSubdirs.has(d.name));
  assert.equal(
    unexpectedSubdirs.length,
    0,
    `dist/ must not contain unexpected subdirectories, found: ${unexpectedSubdirs.map((d) => d.name).join(', ')}`
  );

  assert.ok(fs.existsSync(INSTALL_SCRIPT_PATH) && fs.statSync(INSTALL_SCRIPT_PATH).isFile(), `Missing USB installer at ${INSTALL_SCRIPT_PATH}`);
  const installerText = fs.readFileSync(INSTALL_SCRIPT_PATH, 'utf8');
  assert.ok(installerText.includes('IMBridge.ipa'), 'install-ipa-deb.ts must reference IMBridge.ipa');
  assert.ok(installerText.includes('com.local.imbridge_1.0.0_iphoneos-arm.deb'), 'install-ipa-deb.ts must reference com.local.imbridge_1.0.0_iphoneos-arm.deb');
  assert.ok(installerText.includes("const DEB_PACKAGE_ID = 'com.local.imbridge'"), 'install-ipa-deb.ts must verify com.local.imbridge');
  assert.ok(installerText.includes("const DAEMON_LABEL = 'com.local.imbridged'"), 'install-ipa-deb.ts must check com.local.imbridged');
  assert.ok(installerText.includes("const LEGACY_IPA_BUNDLE_ID = 'com.local.imagentbridge'"), 'install-ipa-deb.ts must define LEGACY_IPA_BUNDLE_ID');
  assert.ok(installerText.includes("'-U', LEGACY_IPA_BUNDLE_ID"), 'install-ipa-deb.ts must uninstall legacy IPA before installing IMBridge.ipa');
  const legacyAppMatches = installerText.match(/com\.local\.imagentbridge(?!daemon)/g) ?? [];
  assert.equal(legacyAppMatches.length, 1, 'install-ipa-deb.ts may only reference com.local.imagentbridge once for legacy IPA uninstall');
  assert.ok(!installerText.includes('com.local.messagebulletindaemon'), 'install-ipa-deb.ts must not reference legacy com.local.messagebulletindaemon');
  assert.ok(!installerText.includes('com.local.imagentbridgedaemon'), 'install-ipa-deb.ts must not contain typo com.local.imagentbridgedaemon');
  assert.ok(installerText.includes('export PATH="/usr/sbin:/usr/bin:/sbin:/bin:$PATH"'), 'install-ipa-deb.ts must set explicit PATH for launchctl/dpkg');
  assert.ok(installerText.includes('libimobiledevice.1.2.1-r1122-win-x64'), 'install-ipa-deb.ts must support libimobiledevice.1.2.1-r1122-win-x64 lookup');
  assert.ok(installerText.includes('HostKeyAlgorithms=+ssh-rsa'), 'install-ipa-deb.ts must pass HostKeyAlgorithms=+ssh-rsa for iOS 7 OpenSSH');
  assert.ok(installerText.includes("[IPROXY_PORT, '22', id]"), 'install-ipa-deb.ts must invoke iproxy with [port, 22, id] for libimobiledevice 1.2.1');
  assert.ok(
    installerText.includes("dpkg-query -W -f=\\'${Status}\\\\n\\' "),
    'install-ipa-deb.ts must verify dpkg-query status cleanly'
  );
  console.log('  [OK] dist/ flat layout and install-ipa-deb.ts verified.');
}

function main(): void {
  verifyIpa();
  verifyDeb();
  verifyDistInstaller();
  verifyFlatWorkspace();
  console.log('[PASS] Track 2 IPA + DEB binary and layout verification succeeded.');
}

main();
