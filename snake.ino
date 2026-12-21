// =========================================================================
// ПОДКЛЮЧЕНИЕ СТАНДАРТНЫХ БИБЛИОТЕК ARDUINO
// =========================================================================
#include <SPI.h>           // Аппаратная шина SPI для матрицы MAX7219 (D11, D13)
#include <EEPROM.h>        // Энергонезависимая память для сохранения рекорда
#include <LiquidCrystal.h> // Библиотека для символьного дисплея LCD 16x2 (Hd44780)

LiquidCrystal lcd(3, 4, 5, 6, 7, 9); // Пины дисплея: (RS, E, D4, D5, D6, D7)

// =========================================================================
// ГЛОБАЛЬНЫЕ ПЕРЕМЕННЫЕ (КООРДИНАТЫ УПАКОВАНЫ В 1 БАЙТ: y * 8 + x)
// =========================================================================
uint8_t s[64], f;                   // Кольцевой буфер сегментов змейки и позиция яблока (0..63)
uint8_t hIdx, tIdx, len;            // Индексы головы, хвоста и текущая длина змейки
uint8_t q[2], qCnt, dir = 1;        // Очередь на 2 поворота и направление (0:Вверх,1:Вправо,2:Вниз,3:Влево)
uint8_t state = 0, bright = 4, menu = 0; // Состояние (0:Меню,1:Игра,2:Пауза,3:Конец), яркость, пункт меню
bool wrap = false, snd = true;      // Режим сквозных стен и флаг включения звука
uint16_t score, best, durSec;       // Текущий счёт, рекорд из EEPROM и длительность раунда (сек)
unsigned long tStep, stepMs = 400, tStart, tPauseTot, tPause, tBtn, tMenu, tLcd; // Таймеры millis()

// =========================================================================
// ФУНКЦИЯ SETUP: ИНИЦИАЛИЗАЦИЯ ПИНОВ, ПАМЯТИ И ДИСПЛЕЕВ
// =========================================================================
void setup() {
  pinMode(2, INPUT_PULLUP); // Кнопка джойстика SW с внутренней подтяжкой к +5В
  pinMode(8, OUTPUT);       // Выход на динамик / зуммер (AudioOut)
  pinMode(10, OUTPUT);      // Выбор чипа CS для драйвера матрицы MAX7219
  randomSeed(analogRead(A2)); // Инициализация генератора случайных чисел шумом с пина A2

  EEPROM.get(0, best);      // Загрузка рекорда; если память чистая (0xFFFF), обнуляем
  if (best == 0xFFFF) EEPROM.put(0, best = 0);

  lcd.begin(16, 2);         // Запуск дисплея 16x2
  SPI.begin();              // Запуск аппаратного SPI

  // Настройка регистров MAX7219: тест выкл (0x0F), 8 строк (0x0B), побитово (0x09), выход из сна (0x0C), яркость (0x0A)
  const uint8_t init[10] = {0x0F, 0, 0x0B, 7, 0x09, 0, 0x0C, 1, 0x0A, bright};
  for (uint8_t i = 0; i < 10; i += 2) {
    digitalWrite(10, LOW); SPI.transfer(init[i]); SPI.transfer(init[i + 1]); digitalWrite(10, HIGH);
  }
}

// =========================================================================
// ФУНКЦИЯ LOOP: ГЛАВНЫЙ ЦИКЛ ИГРЫ
// =========================================================================
void loop() {
  int jx = analogRead(A1), jy = analogRead(A0); // Считывание осей X и Y джойстика (0..1023)
  bool click = (digitalRead(2) == LOW && millis() - tBtn > 250) ? (tBtn = millis(), true) : false; // Антидребезг кнопки
  uint8_t buf[8] = {0}; // Буфер кадра из 8 байт для светодиодной матрицы 8x8

  // -------------------------------------------------------------------------
  // РЕЖИМ 0: СТАРТОВОЕ МЕНЮ НАСТРОЕК
  // -------------------------------------------------------------------------
  if (state == 0) {
    if (millis() - tMenu > 220 && (jx < 300 || jx > 724)) { // Листание пунктов меню по оси X
      menu = (menu + (jx < 300 ? 3 : 1)) % 4;
      if (snd) tone(8, 500, 30);
      tMenu = millis();
    }
    if (click) {
      if (menu == 0) { // Старт новой игры: сброс параметров и размещение змейки по центру (y=4, x=2..4)
        score = 0; len = 3; tIdx = 0; hIdx = 2; dir = 1; qCnt = 0; stepMs = 400;
        s[0] = 34; s[1] = 35; s[2] = 36; // Клетки (2,4), (3,4), (4,4) в формате y*8 + x
        do { f = random(64); } while (f >= 34 && f <= 36); // Генерация первого яблока вне змейки
        tStart = tStep = millis(); tPauseTot = 0; state = 1;
        if (snd) tone(8, 600, 100);
      } else if (menu == 1) { wrap = !wrap; if (snd) tone(8, 700, 40); } // Переключение сквозных стен
      else if (menu == 2) { snd = !snd; if (!snd) noTone(8); else tone(8, 700, 40); } // Вкл/выкл звука
      else { // Изменение яркости матрицы по кругу (0..15)
        bright = (bright + 3) % 16;
        digitalWrite(10, LOW); SPI.transfer(0x0A); SPI.transfer(bright); digitalWrite(10, HIGH);
        if (snd) tone(8, 700, 40);
      }
    }
    // Пиктограммы меню (Play, Стены, Звук, Яркость) + диагональное перечёркивание через XOR при отключении
    static const uint8_t ico[4][8] = {
      {0x10,0x18,0x1C,0x1E,0x1E,0x1C,0x18,0x10}, {0xFF,0x81,0x81,0x81,0x81,0x81,0x81,0xFF},
      {0x08,0x18,0x78,0x78,0x78,0x78,0x18,0x08}, {0x24,0x00,0xBD,0x3C,0x3C,0xBD,0x00,0x24}
    };
    for (uint8_t i = 0; i < 8; i++)
      buf[i] = ico[menu][i] ^ (((menu == 1 && wrap) || (menu == 2 && !snd)) ? (1 << i) : 0);

  // -------------------------------------------------------------------------
  // РЕЖИМ 1: ИГРОВОЙ ПРОЦЕСС
  // -------------------------------------------------------------------------
  } else if (state == 1) {
    // Запись нового направления в очередь на 2 хода с защитой от разворота на 180°
    uint8_t nd = (jy < 300) ? 0 : (jy > 724) ? 2 : (jx < 300) ? 3 : (jx > 724) ? 1 : 255;
    uint8_t lp = qCnt ? q[qCnt - 1] : dir;
    if (nd != 255 && nd != lp && ((nd + 2) % 4) != lp && qCnt < 2) q[qCnt++] = nd;

    if (click) { tPause = millis(); if (snd) tone(8, 400, 80); state = 2; } // Вход в паузу
    else if (millis() - tStep >= stepMs) { // Шаг змейки по неблокирующему таймеру
      tStep = millis();
      if (qCnt) { dir = q[0]; q[0] = q[1]; qCnt--; } // Извлечение команды из очереди

      int8_t nx = (s[hIdx] & 7) + (dir == 1) - (dir == 3); // Новая координата X
      int8_t ny = (s[hIdx] >> 3) + (dir == 2) - (dir == 0); // Новая координата Y
      bool dead = false;

      if (nx < 0 || nx > 7 || ny < 0 || ny > 7) { // Проверка выхода за границы поля 8x8
        if (wrap) { nx = (nx + 8) % 8; ny = (ny + 8) % 8; } else dead = true;
      }
      uint8_t nextPos = (ny << 3) | nx; // Упаковка новой координаты головы в 1 байт
      bool eat = (!dead && nextPos == f); // Проверка съедания яблока

      // Проверка столкновения с телом змейки (хвост не учитывается, если яблоко не съедено)
      for (uint8_t i = 0, idx = hIdx; !dead && i < len - !eat; i++, idx = (idx + 63) % 64)
        if (s[idx] == nextPos) dead = true;

      if (dead) { // Поражение: расчёт времени, сохранение рекорда в EEPROM и переход на экран статистики
        durSec = (millis() - tStart - tPauseTot) / 1000;
        if (score > best) EEPROM.put(0, best = score);
        if (snd) tone(8, 150, 400); state = 3;
      } else {
        s[hIdx = (hIdx + 1) % 64] = nextPos; // Сдвиг головы вперёд в кольцевом буфере
        if (eat) {
          len++; score += 10; if (score > best) best = score; // Начисление очков и ускорение
          if (snd) tone(8, 900, 60);
          if (stepMs > 120) stepMs -= 12;
          if (len == 64) { // Полная победа при заполнении всего поля
            durSec = (millis() - tStart - tPauseTot) / 1000;
            EEPROM.put(0, best); if (snd) tone(8, 1200, 500); state = 3;
          } else { // Поиск свободной клетки для нового яблока
            bool ok;
            do {
              f = random(64); ok = true;
              for (uint8_t i = 0, idx = hIdx; i < len; i++, idx = (idx + 63) % 64)
                if (s[idx] == f) ok = false;
            } while (!ok);
          }
        } else tIdx = (tIdx + 1) % 64; // Подтягивание хвоста, если яблоко не съедено
      }
    }
    // Заполнение буфера кадра: сегменты змейки и мигающее каждые 200 мс яблоко
    for (uint8_t i = 0, idx = tIdx; state == 1 && i < len; i++, idx = (idx + 1) % 64)
      buf[s[idx] >> 3] |= (1 << (7 - (s[idx] & 7)));
    if (state == 1 && (millis() / 200) % 2 == 0) buf[f >> 3] |= (1 << (7 - (f & 7)));

  // -------------------------------------------------------------------------
  // РЕЖИМЫ 2 И 3: ПАУЗА И КОНЕЦ ИГРЫ
  // -------------------------------------------------------------------------
  } else {
    const uint8_t ico[2][8] = {{0,0x66,0x66,0x66,0x66,0x66,0x66,0}, {0x81,0x42,0x24,0x18,0x18,0x24,0x42,0x81}};
    memcpy(buf, ico[state - 2], 8); // Отрисовка иконки паузы или крестика поражения
    if (click) {
      if (state == 2) { tPauseTot += millis() - tPause; tStep = millis(); if (snd) tone(8, 600, 80); state = 1; }
      else { if (snd) tone(8, 500, 60); state = 0; } // Выход в меню после завершения игры
    }
  }

  // Передача 8 байт кадра в регистры строк (0x01..0x08) матрицы MAX7219
  for (uint8_t r = 0; r < 8; r++) {
    digitalWrite(10, LOW); SPI.transfer(r + 1); SPI.transfer(buf[r]); digitalWrite(10, HIGH);
  }

  // -------------------------------------------------------------------------
  // ОБНОВЛЕНИЕ ДИСПЛЕЯ LCD 16x2 (КАЖДЫЕ 150 МС С ДОБИВКОЙ ПРОБЕЛАМИ БЕЗ МЕРЦАНИЯ)
  // -------------------------------------------------------------------------
  if (millis() - tLcd >= 150) {
    tLcd = millis();
    char l1[17], l2[17];
    if (state == 0) {
      const char* mStr[4] = {"> START GAME", "> WALLS MODE", "> SOUND", "> BRIGHTNESS"};
      snprintf(l1, 17, "%-16s", mStr[menu]);
      if (menu == 0) snprintf(l2, 17, "Best: %-10u", best);
      else if (menu == 1) snprintf(l2, 17, "Walls: %-9s", wrap ? "WRAP" : "SOLID");
      else if (menu == 2) snprintf(l2, 17, "Sound: %-9s", snd ? "ON" : "OFF");
      else snprintf(l2, 17, "Level: %u/15     ", bright);
    } else if (state == 1) {
      snprintf(l1, 17, "Score:%-4u L:%-3u", score, len);
      snprintf(l2, 17, "Best:%-4u %lus   ", best, (millis() - tStart - tPauseTot) / 1000);
    } else if (state == 2) {
      snprintf(l1, 17, "== PAUSED ==    "); snprintf(l2, 17, "Score: %-9u", score);
    } else {
      snprintf(l1, 17, "GAME OVER! %us  ", durSec); snprintf(l2, 17, "S:%-4u Best:%-4u", score, best);
    }
    lcd.setCursor(0, 0); lcd.print(l1);
    lcd.setCursor(0, 1); lcd.print(l2);
}
}
