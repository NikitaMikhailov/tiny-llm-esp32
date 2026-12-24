// Тихон в отдельном потоке: страница не замирает, пока он думает.
const text = new TextDecoder, bytes = new TextEncoder;
const zero = new Proxy({}, { get: () => () => 0 });  // движку не нужны ни файлы, ни часы
let e;

const ready = (async () => {
  const [code, model] = await Promise.all(['tikhon.wasm', 'domovoy.bin'].map(async f => {
    const r = await fetch(f);
    if (!r.ok) throw Error(f + ' ' + r.status);
    return r.arrayBuffer();
  }));
  e = (await WebAssembly.instantiate(code, { wasi_snapshot_preview1: zero })).instance.exports;
  e._initialize?.();
  const p = e.model_room(model.byteLength);
  new Uint8Array(e.memory.buffer).set(new Uint8Array(model), p);
  if (!e.start(p, model.byteLength, 112, crypto.getRandomValues(new Int32Array(1))[0])) throw Error('model');
  postMessage({ ready: true, size: model.byteLength });
})();
ready.catch(x => postMessage({ failed: String(x) }));

function write(...parts) {
  const b = bytes.encode(parts.map(s => s.replaceAll('\0', ' ') + '\0').join(''));
  if (b.length > 4096) return false;
  new Uint8Array(e.memory.buffer).set(b, e.input());
  return true;
}

let line = Promise.resolve();
onmessage = ({ data }) => { line = line.then(() => answer(data)).catch(x => postMessage({ id: data.id, error: String(x) })); };

async function answer({ id, messages, temperature, pace }) {
  await ready;
  e.clear();
  for (let i = 0; i + 1 < messages.length; i += 2) if (write(messages[i].content, messages[i + 1].content)) e.remember();
  if (!write(messages.at(-1).content) || !e.ask(temperature)) throw Error('question is too long');
  const t0 = performance.now();
  for (let n, k = 1; (n = e.next()) >= 0; k++) {
    if (pace) await new Promise(r => setTimeout(r, Math.max(0, t0 + k * 1000 / pace - performance.now())));
    if (n) postMessage({ id, text: text.decode(new Uint8Array(e.memory.buffer, e.output(), n)) });
  }
  postMessage({ id, end: true });
}
