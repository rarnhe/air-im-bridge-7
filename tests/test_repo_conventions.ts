import assert from 'node:assert/strict';
import fs from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';

const REPO_ROOT = path.resolve(fileURLToPath(new URL('..', import.meta.url)));
const SRC_DIR = path.join(REPO_ROOT, 'src');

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

function readText(relPath: string): string {
  const full = path.join(REPO_ROOT, relPath);
  assert.ok(fs.existsSync(full) && fs.statSync(full).isFile(), `Missing required file: ${relPath}`);
  return fs.readFileSync(full, 'utf8');
}

function readPlist(relPath: string): { [key: string]: PlistValue } {
  return asDict(parsePlistXml(readText(relPath)), relPath);
}

function walkFiles(dir: string, skipDirNames: Set<string>): string[] {
  const results: string[] = [];
  if (!fs.existsSync(dir)) {
    return results;
  }
  for (const entry of fs.readdirSync(dir, { withFileTypes: true })) {
    if (entry.isDirectory()) {
      if (skipDirNames.has(entry.name)) {
        continue;
      }
      results.push(...walkFiles(path.join(dir, entry.name), skipDirNames));
    } else if (entry.isFile()) {
      results.push(path.join(dir, entry.name));
    }
  }
  return results;
}

function assertFlatSrcHierarchy(): void {
  const nestedDirs: string[] = [];
  for (const entry of fs.readdirSync(SRC_DIR, { withFileTypes: true })) {
    if (!entry.isDirectory()) {
      continue;
    }
    const walkNested = (dir: string, relBase: string): void => {
      for (const child of fs.readdirSync(dir, { withFileTypes: true })) {
        if (child.isDirectory()) {
          const rel = path.join('src', relBase, child.name);
          nestedDirs.push(rel);
          walkNested(path.join(dir, child.name), path.join(relBase, child.name));
        }
      }
    };
    walkNested(path.join(SRC_DIR, entry.name), entry.name);
  }
  assert.equal(nestedDirs.length, 0, `Forbidden second-level directories found under src/: ${nestedDirs.join(', ')}`);
}

function assertNoLegacyRefInclusion(): void {
  const forbiddenToken = 'src' + '_ref';
  const checkDirs = [
    path.join(SRC_DIR, 'bulletin'),
    path.join(SRC_DIR, 'imessage'),
    path.join(SRC_DIR, 'springboard'),
    path.join(SRC_DIR, 'daemon'),
    path.join(REPO_ROOT, 'tests'),
    path.join(REPO_ROOT, 'scripts'),
    path.join(REPO_ROOT, '.github')
  ];
  for (const dir of checkDirs) {
    for (const fpath of walkFiles(dir, new Set())) {
      const content = fs.readFileSync(fpath, 'utf8');
      assert.ok(!content.includes(forbiddenToken), `Forbidden reference to ${forbiddenToken} in ${fpath}`);
    }
  }
}

function assertZeroPythonTooling(): void {
  const refDirName = 'src' + '_ref';
  const pyExt = '.' + 'py';
  const pyWord = 'py' + 'thon';
  const skipDirs = new Set(['.git', 'node_modules', '.theos-cache', 'dist', 'packages', refDirName]);

  for (const fpath of walkFiles(REPO_ROOT, skipDirs)) {
    assert.ok(!fpath.toLowerCase().endsWith(pyExt), `Forbidden ${pyExt} file exists in repository: ${fpath}`);
  }

  const pyPattern = new RegExp(`\\b${pyWord}3?\\b|\\${pyExt}\\b`, 'i');
  const checkTargets = [
    path.join(REPO_ROOT, 'Makefile'),
    path.join(REPO_ROOT, 'package.json'),
    path.join(REPO_ROOT, 'tsconfig.json'),
    ...walkFiles(path.join(REPO_ROOT, 'scripts'), new Set()),
    ...walkFiles(path.join(REPO_ROOT, 'tests'), new Set()),
    ...walkFiles(path.join(REPO_ROOT, '.github'), new Set())
  ];

  for (const target of checkTargets) {
    if (!fs.existsSync(target) || !fs.statSync(target).isFile()) {
      continue;
    }
    const content = fs.readFileSync(target, 'utf8');
    const match = pyPattern.exec(content);
    assert.ok(match === null, `Forbidden ${pyWord} reference "${match?.[0]}" found in ${target}`);
  }
}

function assertPlistsValid(): void {
  const msgPlist = readPlist('src/imessage/AirImessage7IM.plist');
  const flt = asDict(msgPlist.Filter, 'AirImessage7IM.plist Filter');
  assert.ok(Array.isArray(flt.Executables) && flt.Executables.includes('MobileSMS'), 'AirImessage7IM.plist must filter MobileSMS');
  assert.ok(Array.isArray(flt.Executables) && flt.Executables.includes('imagent'), 'AirImessage7IM.plist must filter imagent');
  assert.ok(Array.isArray(flt.Bundles) && flt.Bundles.includes('com.apple.MobileSMS'), 'AirImessage7IM.plist must filter com.apple.MobileSMS');

  const tweakPlist = readPlist('src/springboard/AirImessage7SpringBoard.plist');
  const tweakFilter = asDict(tweakPlist.Filter, 'AirImessage7SpringBoard.plist Filter');
  assert.ok(Array.isArray(tweakFilter.Bundles) && tweakFilter.Bundles.includes('com.apple.springboard'));

  const bbPlist = readPlist('src/bulletin/Info.plist');
  assert.equal(bbPlist.CFBundleIdentifier, 'com.local.airimessage7.bulletin');
  assert.equal(bbPlist.NSPrincipalClass, 'AirImessage7BulletinDataProvider');
  assert.equal(bbPlist.CFBundleExecutable, 'AirImessage7Bulletin');

  const appPlist = readPlist('Resources/Info.plist');
  const manifest = JSON.parse(fs.readFileSync(path.join(REPO_ROOT, "app.manifest.json"), "utf8"));
  assert.equal(manifest.name, appPlist.CFBundleExecutable);
  assert.equal(manifest.displayName, appPlist.CFBundleDisplayName);
  assert.equal(manifest.bundleId, appPlist.CFBundleIdentifier);
  assert.equal(manifest.minIosVersion, appPlist.MinimumOSVersion);
  assert.equal(manifest.tweakName, "AirImessage7IM");
  assert.ok(!fs.existsSync(path.join(SRC_DIR, "Resources")));
  assert.equal(appPlist.CFBundleIdentifier, 'com.local.airimessage7');
  assert.equal(appPlist.CFBundleDisplayName, 'AirImessage7');
  assert.equal(appPlist.CFBundleExecutable, 'AirImessage7');
  assert.equal(appPlist.MinimumOSVersion, '7.0');
  assert.equal(appPlist.UIApplicationExitsOnSuspend, true);

  const daemonPlist = readPlist('src/com.airimessage7.daemon.plist');
  assert.equal(manifest.daemonLabel, daemonPlist.Label);
  assert.deepEqual(daemonPlist.ProgramArguments, ["/usr/local/bin/" + manifest.daemonName]);
  assert.equal(daemonPlist.Label, 'com.airimessage7.daemon');
  assert.deepEqual(daemonPlist.ProgramArguments, ['/usr/local/bin/airimessage7d']);
  assert.equal(daemonPlist.RunAtLoad, true);
  assert.equal(daemonPlist.KeepAlive, true);
}

function assertAppIconsValid(): void {
  const pngSig = Buffer.from([0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a]);
  const resDir = path.join(REPO_ROOT, 'Resources');

  for (const [iconName, expectedDim] of Object.entries(EXPECTED_ICONS)) {
    const iconPath = path.join(resDir, iconName);
    assert.ok(fs.existsSync(iconPath) && fs.statSync(iconPath).isFile(), `Missing icon: Resources/${iconName}`);
    const data = fs.readFileSync(iconPath);
    assert.ok(data.length >= 24 && data.subarray(0, 8).equals(pngSig), `Invalid PNG magic: Resources/${iconName}`);
    const chunkLen = data.readUInt32BE(8);
    const chunkType = data.subarray(12, 16).toString('ascii');
    assert.ok(chunkType === 'IHDR' && chunkLen >= 13, `Missing PNG IHDR chunk: Resources/${iconName}`);
    const width = data.readUInt32BE(16);
    const height = data.readUInt32BE(20);
    assert.deepEqual([width, height], expectedDim, `${iconName}: expected ${expectedDim.join('x')}, got ${width}x${height}`);
  }
}

function assertProtocolAlignment(): void {
  for (const expectedDir of ['imessage', 'springboard', 'daemon', 'bulletin']) {
    const full = path.join(SRC_DIR, expectedDir);
    assert.ok(fs.existsSync(full) && fs.statSync(full).isDirectory(), `Missing expected src/${expectedDir}/ directory`);
  }

  const msgH = readText('src/imessage/message_core.h');
  const msgM = readText('src/imessage/MessageHook.m');
  const bbM = readText('src/bulletin/AirImessage7BulletinDataProvider.m');
  const tweakM = readText('src/springboard/Tweak.m');
  const bbMk = readText('src/bulletin/Makefile');

  assert.ok(msgH.includes('com.local.airimessage7'));
  assert.ok(tweakM.includes('com.local.airimessage7'));
  assert.ok(tweakM.includes('/usr/local/bin/airimessage7d'));
  assert.ok(bbM.includes('com.local.airimessage7.bulletin'));
  assert.ok(tweakM.includes('com.local.airimessage7.bulletin'));
  assert.ok(bbM.includes('AirImessage7BulletinDataProvider'));
  assert.ok(tweakM.includes('AirImessage7BulletinDataProvider'));

  for (const darwinName of [
    'com.local.airimessage7.toggle',
    'com.local.airimessage7.start',
    'com.local.airimessage7.stop'
  ]) {
    assert.ok(msgM.includes(darwinName), `Missing ${darwinName} in MessageHook.m`);
    assert.ok(tweakM.includes(darwinName), `Missing ${darwinName} in Tweak.m`);
  }

  assert.ok(bbM.includes('com.local.airimessage7.notify'));
  assert.ok(tweakM.includes('com.local.airimessage7.notify'));
  assert.ok(bbM.includes('com.local.airimessage7.bbplugin'));
  assert.ok(tweakM.includes('com.local.airimessage7.bbplugin'));

  assert.ok(msgH.includes('8788') && tweakM.includes('8788'));
  assert.ok(msgH.includes('8789'));
  assert.ok(
    msgH.includes('IMB_DEFAULT_BRIDGE_HANDLE') &&
      msgH.includes('"airimessage7@air"') &&
      (msgM.includes('"airimessage7@air"') || msgM.includes('IMB_DEFAULT_BRIDGE_HANDLE'))
  );
  assert.ok(msgM.includes('FZMessage'));
  assert.ok(msgM.includes('didSendMessage:forChat:style:'));
  assert.ok(msgM.includes('didReceiveMessage:forChat:style:'));
  assert.ok(msgM.includes('sendMessage:toChat:style:account:'));
  assert.ok(msgM.includes('activeSessions') && msgM.includes('createSessionIfNecessary'));
  assert.ok(msgM.includes('CNFRegWizardController'));
  assert.ok(msgM.includes('IMAccount') && msgM.includes('IMDAccount'));
  assert.ok(msgM.includes('registrationAlertInfo'));
  assert.ok(msgM.includes('registrationError'));
  assert.ok(msgM.includes('setRegistrationStatus:error:alertInfo:'));
  assert.ok(msgM.includes('notifyDidSendMessageID:'));
  assert.ok(msgM.includes('didReceiveMessageDeliveryReceiptForMessageID:date:'));
  assert.ok(msgM.includes('isAccountActive:'));
  assert.ok(msgM.includes('processMessageForSending:toChat:style:completionBlock:'));

  for (const iconName of [
    'Icon-76@2x.png',
    'Icon-76.png',
    'Icon-60@2x.png',
    'Icon-On-76@2x.png',
    'Icon-On-76.png',
    'Icon-On-60@2x.png'
  ]) {
    assert.ok(tweakM.includes(iconName), `Missing icon filename ${iconName} in Tweak.m`);
  }

  assert.ok(bbMk.includes('/System/Library/BulletinBoardPlugins'));
  assert.ok(bbMk.includes('Info.plist'));
  assert.ok(bbMk.includes('AirImessage7Bulletin'));

  assert.ok(msgM.includes('richtext_core.h'));
  assert.ok(msgM.includes('CKTextBalloonView'));
  assert.ok(msgM.includes('CKBalloonTextView'));
  assert.ok(msgM.includes('signed char *error'), 'CKConversation canSendWithError: must use signed char *error, never id *');
  assert.ok(!msgM.includes(', id *err'), 'MessageHook.m must not use bare id * under ARC for NSError** out params');
  for (const srcFile of walkFiles(SRC_DIR, new Set())) {
    const srcContent = fs.readFileSync(srcFile, 'utf8');
    assert.ok(!srcContent.includes('object_setIvar'), `Forbidden unsafe object_setIvar in ${srcFile}`);
    assert.ok(!srcContent.includes('banner' + '.plist'), `Deprecated banner.plist reference must not appear in ${srcFile}`);
  }

  assert.ok(tweakM.includes('SBBannerController'));
  assert.ok(tweakM.includes('SBBannerContextView'));
  assert.ok(tweakM.includes('SBDefaultBannerTextView'));
  assert.ok(tweakM.includes('SBDefaultBannerView'));
  assert.ok(tweakM.includes('allowsUninstall'));
  assert.ok(tweakM.includes('SBLeafIcon'));
  assert.ok(tweakM.includes('SBApplication'));
  assert.ok(tweakM.includes('iconAllowsUninstall:'));
  assert.ok(tweakM.includes('SBIconView'));
  assert.ok(tweakM.includes('_updateCloseBoxAnimated:'));
  assert.ok(tweakM.includes('SBAlertItemsController'));
  assert.ok(tweakM.includes('imb_should_suppress_imessage_alert'));
  assert.ok(tweakM.includes('banner.json'));
  assert.ok(tweakM.includes('NSJSONSerialization'));
  assert.ok(tweakM.includes('imb_banner_store_resolve'));
  assert.ok(tweakM.includes('top_offset_ratio'));
  assert.ok(tweakM.includes('imb_banner_compute_centered_text_rect'));
  assert.ok(tweakM.includes('seedBulletin'));
  assert.ok(tweakM.includes('SBBannerContainerView'));
  assert.ok(tweakM.includes('SBBannerContainerViewController'));
  assert.ok(tweakM.includes('UIKeyboardWillShowNotification'));
  assert.ok(tweakM.includes('UIKeyboardWillHideNotification'));
  assert.ok(tweakM.includes('self.bounds') || tweakM.includes('container.bounds'));

  /* Ensure deprecated virtual handles are completely removed */
  const bannedHandles = ['-' + 'banner', 'bot' + '@local'];
  const scanDirs = [
    SRC_DIR,
    path.join(REPO_ROOT, 'tests'),
    path.join(REPO_ROOT, 'scripts'),
    path.join(REPO_ROOT, '.github')
  ];
  for (const dir of scanDirs) {
    for (const fpath of walkFiles(dir, new Set())) {
      const lower = fs.readFileSync(fpath, 'utf8').toLowerCase();
      for (const banned of bannedHandles) {
        assert.ok(!lower.includes(banned), `Deprecated handle "${banned}" must not appear in ${fpath}`);
      }
    }
  }
}

function main(): void {
  assertFlatSrcHierarchy();
  assertNoLegacyRefInclusion();
  assertZeroPythonTooling();
  assertPlistsValid();
  assertAppIconsValid();
  assertProtocolAlignment();
  console.log('[PASS] test_repo_conventions: all hierarchy, zero-script, icon, plist, and protocol checks passed.');
}

main();
