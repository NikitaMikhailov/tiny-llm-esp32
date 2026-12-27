// Экран OLED 0,96" (SSD1306, I2C) в печке: SDA - D21, SCL - D22, питание 3V3. Без экрана прошивка работает как раньше.
#pragma once
#include "stove.h"

extern Stove stove;

void screen_begin();
void screen_tick();       // звать часто; сам находит экран, в том числе подключённый на ходу
int screen_address();     // 0 = экрана нет
bool screen_swapped();    // SDA и SCL перепутаны местами: работаем и так
