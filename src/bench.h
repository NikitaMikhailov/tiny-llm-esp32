// Замеры для тестовой сборки: /bench. Что медленнее - читать flash или считать?
#pragma once
#include <soc/spi_reg.h>

struct ReadJob { const uint32_t *p; size_t words; volatile uint32_t sum; };
static void IRAM_ATTR read_part(void *a, int part) {
  ReadJob &j = *(ReadJob *)a;
  const uint32_t *p = j.p + (part ? j.words / 2 : 0), *e = p + j.words / 2;
  uint32_t s = 0;
  for (; p < e; p += 8) s += p[0] + p[1] + p[2] + p[3] + p[4] + p[5] + p[6] + p[7];
  j.sum = j.sum + s;
}

static void bench(const uint32_t *flash) {
  const uint32_t c = REG_READ(SPI_CTRL_REG(0));
  io.printf("flash mode %s, clock reg %08x, cpu %u MHz\n", c & SPI_FREAD_QIO ? "QIO" : c & SPI_FREAD_QUAD ? "QOUT" : c & SPI_FREAD_DIO ? "DIO" : c & SPI_FREAD_DUAL ? "DOUT" : "SIO",
            (unsigned)REG_READ(SPI_CLOCK_REG(0)), (unsigned)getCpuFrequencyMhz());
  const size_t n = 1 << 18;  // 1 МБ
  ReadJob j = {flash, n, 0};
  uint32_t t = micros();
  read_part(&j, 0); read_part(&j, 1);
  const float one = 4.0f * n / (micros() - t);
  t = micros();
  both_cores(read_part, &j);
  io.printf("flash read: one core %.1f MB/s, two cores %.1f MB/s\n", one, 4.0f * n / (micros() - t));
  g.profile = true;
  for (int i = 0; i < 6; i++) g.prof[i] = 0;
  t = micros();
  for (int i = 0; i < 4; i++) { const int id = 100 + i; g.forward(&id, 1, i); }
  const uint32_t all = micros() - t;
  g.profile = false;
  static const char *nm[] = {"qkv", "out", "up", "down", "logits", "attention"};
  io.printf("token %u us:", (unsigned)all / 4);
  for (int i = 0; i < 6; i++) io.printf(" %s %u", nm[i], (unsigned)g.prof[i] / 4);
  const int ids[] = {5, 6, 7};
  t = micros();
  g.forward(ids, 3, 0, false);
  io.printf("\n3 prompt tokens together: %u us\n", (unsigned)(micros() - t));
}
