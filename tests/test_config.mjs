import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import vm from 'node:vm';
const rules = readFileSync(new URL('../src/daemon/config.js', import.meta.url), 'utf8');
const command = vm.runInNewContext(rules + '\nconfigCommand');
const banner = 'config@airbanner7', voice = 'config@airvoice7';
const b = '{"banner":{"top_offset_ratio":0.9,"show_title":false,"font_size":15},"apps":{"com.apple.mobilecal":{"show_title":true}}}';
const v = '{"asrUrl":"https://example.org/asr","asrApiKey":"dummy","asrModel":"test","llmUrl":"https://example.org/llm","llmApiKey":"","llmModel":"test","wakePrefixes":["问一下"],"timeoutMs":15000}';
for (const [account, file] of [[banner,b],[voice,v]]) {
    for (const query of ['你好','apps','get']) assert.equal(command(account, query, file).reply, file);
    assert.deepEqual(JSON.parse(command(account,file,file).write), JSON.parse(file));
    for (const input of ['{}','[]','null','true','42','"abc"','{broken','{"bad":1}',account === voice ? b : v]) {
        const result = command(account,input,file);
        assert.ok(result.error && !result.write && !result.reply, input);
    }
}
assert.equal(command('other','get',v), null);
assert.equal(JSON.parse(command(voice,'{"timeoutMs":500}',v).write).asrApiKey,'dummy');
assert.equal(JSON.parse(command(banner,'{"banner":{"font_size":8}}',b).write).banner.font_size,8);
for (const invalid of [{timeoutMs:0},{asrApiKey:1},{wakePrefixes:[3]},{llmUrl:"bad"}])
    assert.ok(command(voice,JSON.stringify(invalid),v).error);
for (const invalid of [{banner:{top_offset_ratio:1.01}},{banner:{show_title:1}},{apps:{'com.test':{font_size:-1}}}])
    assert.ok(command(banner,JSON.stringify(invalid),b).error);
console.log('[PASS] configuration accounts, reads, writes, isolation and rejection');
