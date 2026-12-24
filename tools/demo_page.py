"""Страница демо из страницы платы: дизайн общий, вместо платы отвечает worker.js. Запускает tools/demo.sh."""
import re, shutil
from pathlib import Path
root = Path(__file__).parent.parent
s = (root / "web/index.html").read_text()


def swap(a, b):
    global s
    assert s.count(a) == 1, (s.count(a), a[:70])
    s = s.replace(a, b)


def cut(a, b, new=""):
    """Заменить всё от a до b, не включая b."""
    global s
    assert s.count(a) == 1 and s.count(b) == 1, (a, b)
    i = s.index(a); s = s[:i] + new + s[s.index(b, i):]


swap("<title>Домовой Тихон</title>", '<title>Домовой Тихон</title>\n<meta name="description" content="Русская языковая модель, которая помещается на обычной ESP32. Здесь она работает прямо в браузере.">')
swap(">Ищу плату…<", ">Просыпается…<")
swap(">О плате</button>", ">О Тихоне</button>")
swap("Домовой Тихон целиком живёт на плате ESP32, без интернета и облаков. Говорит коротко, ворчит охотно и помнит только последние несколько реплик.",
     "Домовой Тихон придуман для платы ESP32 размером со спичечный коробок. Здесь та же модель работает прямо в вашем браузере, сообщения никуда не отправляются. Он говорит коротко, ворчит охотно и помнит только последние несколько реплик.")
cut('<dialog id="about"', "<script>", '''<dialog id="about" aria-labelledby="ah">
  <h2 id="ah">О Тихоне</h2>
  <p>Маленькая русская языковая модель, обученная с нуля. Знает только свой мир: дом, тапки, мышей и молоко. Советам и фактам не верьте.</p>
  <dl><dt>Параметров</dt><dd>4,0 млн</dd><dt>Размер</dt><dd>1,25 МБ</dd><dt>Помнит</dt><dd>3–4 реплики</dd><dt>На плате</dt><dd>13 токенов/с</dd></dl>
  <h3><label for="temp" style="margin:0">Фантазия</label></h3>
  <input type="range" id="temp" min="0" max="1.4" step="0.1">
  <div class="ends"><span>Всегда один ответ</span><span>Бессмыслица</span></div>
  <label class="pace"><input type="checkbox" id="pace" checked> Говорить со скоростью платы</label>
  <h3>Устроено открыто</h3>
  <p class="links2"><a href="https://github.com/NikitaMikhailov/tiny-llm-esp32" target="_blank" rel="noopener">Код и прошивка</a><a href="https://huggingface.co/nikita-bear/tikhon-domovoy-4m" target="_blank" rel="noopener">Модель</a><a href="https://huggingface.co/datasets/nikita-bear/tikhon-domovoy-dialogs" target="_blank" rel="noopener">Диалоги</a></p>
  <div class="row"><button class="go" type="button" data-close>Закрыть</button></div>
</dialog>

''')
swap(".row{display:flex", ".pace{display:flex;gap:10px;align-items:center;margin-top:20px}.pace input{width:20px;height:20px;accent-color:var(--act)}\n.links2{display:flex;flex-wrap:wrap;gap:6px 18px}a{color:inherit;text-underline-offset:4px}\n.row{display:flex")
swap("let st=null,", '''const tikhon=new Worker('worker.js'),wait4={};let nextId=0,st=null,''')
swap("плата сама их не хранит", "движок сам их не хранит")
swap("!st?'Плата не отвечает':'Сидит за микросхемой, слушает'", "!st?'Просыпается…':'Слушает'")
cut("  let speed=0,dog;", "    if(!p.textContent)p.textContent='…';", '''  try{
    if(!st)state('Просыпается…');
    await new Promise((ok,no)=>{
      const id=++nextId;
      wait4[id]=m=>{
        if(m.text){if(!p.textContent){state('Ворчит…');mood('talk')}p.textContent+=m.text;log.scrollTop=log.scrollHeight}
        if(m.end||m.error){delete wait4[id];m.end?ok():no(Error(m.error))}
      };
      tikhon.postMessage({id,temperature:+$('temp').value,pace:$('pace').checked?13:0,messages:[...talk.slice(-10),{role:'user',content:q}]});
    });
''')
cut("    const m=errs[e.message]||", "    if(p.textContent)add('he err',m)", "    const m=errs[e.message.replace('Error: ','')]||'Тихон не проснулся. Обновите страницу и спросите ещё раз.';\n")
swap(",'busy, try again':'Тихон отвечает другим. Спросите ещё раз через несколько секунд.'", "")
swap("  clearTimeout(dog);busy=false;", "  busy=false;")
swap("  if(speed)state(`Ответил, ${n1(speed)} токена в секунду`);else idle();\n", "  idle();\n")
swap("const n1=x=>x.toFixed(1).replace('.',',');\n", "")
cut("function facts(){", "</script>", '''$('more').onclick=()=>$('about').showModal();
tikhon.onmessage=({data:m})=>{
  if(m.id)return wait4[m.id]?.(m);
  if(m.ready){st=m;$('led').classList.add('on');if(!busy)idle()}
  else if(m.failed)fail();
};
function fail(){state('Не проснулся, обновите страницу');for(const w of Object.values(wait4))w({error:'load'})}
tikhon.onerror=fail;
''')
for bad in ("wifi", "Wi-Fi", "/api/", "speed", "dog"): assert bad not in s, bad
out = root / "build/hf/demo"
(out / "index.html").write_text(s)
shutil.copy(root / "hf/demo/README.md", out)
print("страница демо:", len(s.encode()), "байт")
