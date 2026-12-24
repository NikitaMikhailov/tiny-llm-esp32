---
title: Домовой Тихон
emoji: 🧦
colorFrom: blue
colorTo: indigo
sdk: static
pinned: false
license: mit
short_description: Russian 4M LLM for ESP32, running in your browser
models: [nikita-bear/tikhon-domovoy-4m]
datasets: [nikita-bear/tikhon-domovoy-dialogs]
---
# Домовой Тихон в браузере

Русская языковая модель на 4 млн параметров, сделанная для обычной ESP32. Здесь тот же движок C++ собран в WebAssembly:
модель весит 1,25 МБ, работает на вашем устройстве, сообщения никуда не отправляются.

[Модель](https://huggingface.co/nikita-bear/tikhon-domovoy-4m), [диалоги](https://huggingface.co/datasets/nikita-bear/tikhon-domovoy-dialogs), [код и прошивка](https://github.com/NikitaMikhailov/tiny-llm-esp32).
