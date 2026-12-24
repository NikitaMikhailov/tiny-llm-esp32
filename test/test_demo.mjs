// Демо для браузера отвечает так же, как движок на Mac: node test/test_demo.mjs <программа из host/guppy_main.cpp>
import { execFileSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
const dir = 'build/hf/demo/', file = f => readFileSync(dir + f);
const got = new Map; let wake;
globalThis.fetch = async f => ({ ok: true, arrayBuffer: async () => { const b = file(f); return b.buffer.slice(b.byteOffset, b.byteOffset + b.length); } });
globalThis.postMessage = m => { if (m.failed) throw Error(m.failed); if (m.text) got.set(m.id, (got.get(m.id) || '') + m.text); if (m.end || m.error) wake(m.error); };
(0, eval)(file('worker.js').toString());
let id = 0, tokens = 0;
async function talk(turns, temperature = 0) {
  const messages = [], out = [];
  for (const q of turns) {
    messages.push({ content: q }); id++;
    const err = await new Promise(r => { wake = r; globalThis.onmessage({ data: { id, messages: [...messages], temperature, pace: 0 } }); });
    out.push(err || got.get(id) || ''); messages.push({ content: out.at(-1) });
  }
  return out;
}
const lines = f => readFileSync(`domovoy/${f}.txt`, 'utf8').split('\n').filter(l => l && l[0] != '#');
const talks = [...lines('exam_dialog').map(l => l.split(' => ')[0].split(' / ')), ...['exam3', 'exam_sos'].flatMap(f => lines(f).map(l => [l.split('|')[0]]))];
let same = 0; const t0 = performance.now();
const mine = []; for (const t of talks) mine.push(await talk(t));
const sec = (performance.now() - t0) / 1000;
talks.forEach((t, i) => {
  const mac = execFileSync(process.argv[2], ['model/domovoy.bin', '--talk', '0', ...t], { encoding: 'utf8' }).trim().split('\n');
  if (mac.join('|') == mine[i].join('|')) same++; else console.log(t, mine[i], mac);
});
console.log(`разговоров как на Mac: ${same} из ${talks.length}, ${id} ответов за ${sec.toFixed(1)} с`);
const long = await talk(['слово '.repeat(60)]), odd = await talk(['', '???', 'ё\u0000\u0000ж', '😀', 'Hello']);
console.log('странные вопросы:', long, odd);
const warm = new Set; for (let i = 0; i < 8; i++) warm.add((await talk(['Где мои тапки?'], .5))[0]); console.log('разных ответов при фантазии 0,5:', warm.size);
if (same < talks.length * .9 || warm.size < 2) process.exit(1);
