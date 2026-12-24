# Что было до Тихона

## Сказки: stories260K

int8-движок для моделей формата llama2.c. Рассчитан на ESP32 без PSRAM.

| Путь | Что это |
|---|---|
| `src/llm.cpp` | движок: трансформер, KV-кэш, токенизатор |
| `src/main.cpp` | прошивка: диалог через USB |
| `tools/convert.py` | float32 → int8 и упаковка во flash |
| `host/main.cpp` | тот же движок на Mac |
| `test/test_engine.py` | сверка с эталоном на случайной модели |

## Команды

Веса скачайте с https://huggingface.co/karpathy/tinyllamas (папка `stories260K`) в `model/`.

    python3 test/test_engine.py
    python3 tools/convert.py model/stories260K.bin model/tok512.bin --header src/model_data.h
    c++ -std=c++17 -O2 src/llm.cpp host/main.cpp -o llm && ./llm model/model.tlm "Once upon a time"
    uvx platformio run -e stories -t upload
    uv run --with pyserial python tools/chat.py

В чате: любой текст — начало сказки, `/temp 0.8`, `/topp 0.9`, `/len 200` — настройки.
Если прошивка не начинается, удерживайте кнопку BOOT на плате.

Модель `stories260K` понимает только английский и пишет простые детские истории.

## Измерено на ESP32-D0WD-V3 (240 МГц, 4 МБ flash, без PSRAM)

- 28,9 токена/с на 200 токенах, 21,0 на полном контексте 512 (внимание дорожает с длиной)
- модель 281 КБ во flash, 197 КБ RAM, свободно ещё около 119 КБ
- `/check 40`: 560 чтений модели без ошибок, 28 одинаковых генераций, NaN нет

## Почему не обычный монитор порта

Встроенный драйвер macOS для CP2102 иногда бесконечно повторяет последний USB-пакет (сплошные `>`).
`tools/chat.py` просит плату слать нумерованные кадры с контрольной суммой и отбрасывает повторы.

## Прежде чем прошивать

Старое содержимое платы можно сохранить целиком:

    uvx esptool --port /dev/cu.usbserial-0001 --baud 230400 read-flash 0 0x400000 backup.bin

В такой копии могут быть пароли Wi-Fi: не публикуйте её.

## Чат-рыбка GuppyLM (8,1M параметров)

Движок тот же, что у Тихона, страница теперь общая, русская. Веса в репозиторий не входят, скачайте их сами:

    mkdir -p model/guppy && cd model/guppy
    curl -LO https://huggingface.co/arman-bd/guppylm-9M/resolve/main/pytorch_model.bin
    curl -LO https://huggingface.co/arman-bd/guppylm-9M/resolve/main/tokenizer.json
    cd ../..

    tools/flash_guppy.sh                              # собрать и записать прошивку и модель (около 2 минут)
    tools/flash_app.sh                                # обновить только прошивку и страницу
    uv run --with pyserial python tools/chat.py       # чат по USB; /wifi - адреса, /forget - забыть домашнюю сеть

**Wi-Fi.** Без сохранённой сети плата создаёт свою, `Guppy-XXXX` (пароль покажет `/wifi`), страница: http://192.168.4.1.
После настройки она в домашней сети: http://guppy.local. Если сеть пропала на 40 секунд, снова появляется `Guppy-XXXX`.
Забыть сеть: держать кнопку BOOT 3 секунды. Пароль домашней сети хранится на плате незашифрованным.
Страницей и API может пользоваться любой в вашей сети; менять Wi-Fi - только подключённые к сети платы.

**API** в формате OpenAI, ключ не проверяется, помнится только последний вопрос:

    curl http://guppy.local/v1/chat/completions -d '{"model":"guppy","messages":[{"role":"user","content":"hi"}]}'

**Проверки**

    uv run --with numpy --with 'tokenizers<1' python test/test_guppy.py     # движок против эталона
    c++ -std=c++17 -g -fsanitize=address,undefined -o /tmp/t test/test_net.cpp && /tmp/t
    tools/flash_app.sh guppy_test && uv run --with pyserial python test/test_board.py; tools/flash_app.sh

Модель: https://huggingface.co/arman-bd/guppylm-9M (MIT). Веса: FFN по 6 уровней (3 веса в байте), остальное по 8 (3 бита).
Flash занята почти целиком: модель 3 125 176 байт из 3 125 248, прошивка около 996 КБ из 1003.
Понимает только английский. Вернуть сказки: `uvx platformio run -e stories -t upload`.

`temperature` по умолчанию 0,5: при 0,7 сжатая модель изредка склеивает слова.
### Оптимизация: было и стало (23.12.2026, ESP32-D0WD-V3, с Wi-Fi)

| Шаг | Токенов/с | Пауза перед ответом (11-12 токенов) | Контекст |
|---|---|---|---|
| Умножение весов по одному | 3,2 | 3,0 с | 56-64 |
| Таблицы готовых сумм вместо умножений | 4,8 | 2,0 с | - |
| Быстрее строим таблицы, вопрос по 3 токена за проход, общее начало из кэша | 5,6 | 1,1-1,3 с | 56 |
| Память разговора 3 бита вместо 4 | 5,5 | 1,1-1,3 с | 72 |

Предел скорости при этом размере модели - чтение flash: 26 МБ/с, то есть около 120 мс на токен (8 токенов/с). Сейчас около 180.
Чтобы пойти дальше, нужна модель меньше в байтах. Замеры: `tools/flash_app.sh guppy_test`, затем `/bench` в чате.
Грабли: контекст лежит в IRAM, её можно читать только словами по 32 бита (см. `oct` в guppy.cpp).
Проверка по Wi-Fi: `python3 test/test_wifi.py`. Подключение по USB может перезапустить плату, в сеть она вернётся сама.
