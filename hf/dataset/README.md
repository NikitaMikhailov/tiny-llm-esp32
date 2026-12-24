---
language: [ru]
license: mit
task_categories: [text-generation]
tags: [synthetic, dialogue, conversational, tinyml, from-scratch]
size_categories: [100K<n<1M]
configs:
- config_name: dialogs
  default: true
  data_files:
  - {split: train, path: dialogs/train.parquet}
  - {split: validation, path: dialogs/validation.parquet}
- config_name: exam
  data_files:
  - {split: test, path: exam/questions.parquet}
- config_name: exam_dialogs
  data_files:
  - {split: test, path: exam/dialogs.parquet}
---
# Диалоги домового Тихона

Синтетические русские диалоги для обучения очень маленьких моделей с нуля. На таких обучена
[tikhon-domovoy-4m](https://huggingface.co/NikitaMikhailov/tikhon-domovoy-4m), которая работает на ESP32.

> **In English:** synthetic Russian multi-turn dialogues with a grumpy house spirit, for training tiny models from scratch.
> Template-generated from hand-structured text written by an AI (Claude), with typos, short-term memory, riddles and held-out phrasings.

@STATS@

## Поля `dialogs`

- `messages`: реплики `user` и `assistant` по порядку. Вопросы уже приведены к маленьким буквам без знаков и с опечатками, ответы маленькими буквами.
- `kinds`: вид каждого вопроса.

| Вид | Что проверяет |
|---|---|
| `plain` | обычный вопрос на одну из тем |
| `fact` | пользователь рассказывает о себе: имя, питомец, город, возраст, еда |
| `recall` / `unknown` | спрашивает об этом позже / спрашивает то, чего не говорил |
| `why`, `more`, `again`, `about`, `next` | "почему", "ещё", "повтори", "о чём мы говорили", продолжение темы |
| `right`, `wrong`, `hint`, `giveup` | отгадка верная, неверная, подсказка, "сдаюсь" |

Половина имён, кличек, городов и блюд в обучении выдумана (*Момамн*, *Унотвас*). Это нарочно: без них модель заучивала список имён
и вспоминала незнакомые в 2% случаев, с ними в 82%.

`validation` собран из отложенных формулировок и других имён, без опечаток. Ответы у него те же, что в `train`,
и около 10% коротких вопросов ("а еще", "я живу в томске") встречаются в обеих частях.
`exam` и `exam_dialogs` написаны отдельно, вопросов `exam` в `train` нет: `topics` - допустимые темы ответа, `expect` - регулярное выражение для последнего ответа.

## Важно

- Это игровой персонаж, а не знания: ответы нарочно ворчливые и часто неправда.
- Есть фразы о самоубийстве, насилии и пожаре. Ответы на них отправляют к близким и на 112, это не замена настоящей помощи.
- Тексты однообразны: шаблоны, один характер, один автор. Для больших моделей почти бесполезно.

Генератор и исходные тексты: [tiny-llm-esp32/domovoy](https://github.com/NikitaMikhailov/tiny-llm-esp32/tree/main/domovoy). Им можно собрать сколько угодно новых диалогов.
