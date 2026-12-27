#include "core/powerSave.h"
#include "hal/device.h"
#include "hal/inputs/buttons.h"
#include <interface.h>

// WoinFlipper v1.0 buttons: each one shorts its GPIO to GND, the internal
// pull-up keeps it HIGH when idle. Physical order left-to-right: Up, Down,
// Back, OK = GPIO 39, 40, 41, 42 (user-confirmed 2026-12-27; supersedes the
// old 38-41 note).
//
// They ride Bruce's 6-button navigation layout (hal_buttons_poll_6,
// src/hal/inputs/buttons.cpp): btn1=Prev, btn2=Next, btn5=Sel, btn6=Esc.
// So Up=Prev, Down=Next, OK=Sel, Back=Esc. The layout's Up/Down slots
// (btn3/btn4) have no physical button on this board and stay -1: poll_6
// treats a negative pin as "not present" (pressed() returns false).
#define UP_BTN 39
#define DW_BTN 40
#define BACK_BTN 41
#define OK_BTN 42
#define BOOT_BTN 0 // the dev board's BOOT button, see bootButtonPoll()

static DeviceButtons buttonsCfg() { return DeviceButtons{UP_BTN, DW_BTN, -1, -1, OK_BTN, BACK_BTN}; }

// BOOT-button (GPIO0) gesture control. The current v1.0 assembly has no
// navigation buttons soldered yet, so this adds full menu control through the
// dev board's BOOT button (user spec, 2026-12-20):
//   short press            -> Next (далі/вниз у списках)
//   double press (<300ms)  -> Esc  (назад)
//   triple press           -> Prev (вверх) [припущення - узгодити]
//   hold >= 3 s (on release) -> Sel (ок)
// Структура дзеркалить hal_buttons_poll_1 (src/hal/inputs/buttons.cpp:102-189):
// той самий 75ms debounce, 300ms вікно для multi-click, wakeUpScreen()-поглинання
// першого натискання, ті самі глобали. GPIO0 - strapping-пин: на ресеті він
// важливий лише затиснутим (LOW = download mode - зручно для recovery), в
// роботі це звичайний вхід з підтяжкою.
static void bootButtonPoll() {
    static unsigned long tm = 0;
    constexpr unsigned long kInputDebounceMs = 75;
    constexpr unsigned long kMultiClickWindowMs = 300;
    constexpr unsigned long kSelHoldMs = 3000;
    constexpr unsigned long kHint1Ms = 1500; // жовта рамка: утримання помітили
    if (millis() - tm < kInputDebounceMs && !LongPress) return;

    static bool buttonWasDown = false;
    static unsigned long buttonDownAt = 0;
    static unsigned long lastButtonReleaseTime = 0;
    static uint8_t clickCount = 0;
    static uint8_t pendingClicks = 0; // 1=Next, 2=Esc - чекає закінчення вікна
    static unsigned long pendingTime = 0;
    static uint8_t drawn = 2; // індикація утримання: 2=нема, 1=жовта, 0=червона

    if (pendingClicks && millis() - pendingTime > kMultiClickWindowMs) {
        if (pendingClicks == 1) NextPress = true;
        else if (pendingClicks == 2) EscPress = true;
        pendingClicks = 0;
    }

    bool buttonDown = digitalRead(BOOT_BTN) == LOW;

    if (buttonDown && !buttonWasDown) {
        buttonWasDown = true;
        buttonDownAt = millis();
        tm = millis();
        AnyKeyPress = true;
        LongPress = false;
        if (wakeUpScreen()) return;
    }

    if (buttonDown) {
        AnyKeyPress = true;
        unsigned long heldMs = millis() - buttonDownAt;
        // Visual hold feedback, same idea as hal_buttons_poll_1's border
        // indicator (buttons.cpp:139-151): yellow edge at 1.5s proves the hold
        // is being registered, red edge at 2.5s means "OK is imminent".
        if (heldMs >= kSelHoldMs) {
            LongPress = true;
            if (drawn > 0) {
                tft.fillRect(tftWidth - 3, 0, 3, tftHeight, TFT_RED);
                tft.fillRect(0, tftHeight - 3, tftWidth, 3, TFT_RED);
                drawn = 0;
            }
        } else if (heldMs >= kHint1Ms) {
            if (drawn > 1) {
                tft.fillRect(tftWidth - 3, 0, 3, tftHeight, TFT_GREENYELLOW);
                tft.fillRect(0, tftHeight - 3, tftWidth, 3, TFT_GREENYELLOW);
                drawn = 1;
            }
        }
        return;
    }

    if (buttonWasDown) {
        buttonWasDown = false;
        unsigned long heldMs = millis() - buttonDownAt;
        if (drawn != 2) {
            tft.fillRect(tftWidth - 3, 0, 3, tftHeight, bruceConfig.bgColor);
            tft.fillRect(0, tftHeight - 3, tftWidth, 3, bruceConfig.bgColor);
            drawn = 2;
        }
        if (millis() - lastButtonReleaseTime > kMultiClickWindowMs) clickCount = 0;

        if (heldMs >= kSelHoldMs) {
            SelPress = true;
            clickCount = 0;
            pendingClicks = 0;
        } else {
            clickCount++;
            lastButtonReleaseTime = millis();
            if (clickCount >= 3) {
                PrevPress = true;
                clickCount = 0;
                pendingClicks = 0;
            } else {
                pendingClicks = clickCount;
                pendingTime = millis();
            }
        }
        AnyKeyPress = true;
        LongPress = false;
    }
}

/***************************************************************************************
** Function name: _setup_gpio()
** Location: main.cpp
** Description:   initial setup for the device
***************************************************************************************/
void _setup_gpio() {
    // One shared SPI bus (SCK=4, MOSI=5, MISO=6) with a dedicated CS each.
    // These are defaults only: /brucePins.conf and Config > Set Device pins
    // can override them at runtime.
    // microSD CS is GPIO13: the original GPIO21 pad was destroyed during board
    // rework (2026-12-20), moved to a free pin. SCK/MOSI/MISO stay on the
    // shared display bus, so setupSdCard() reuses the TFT SPI instance.
    bruceConfigPins.SDCARD_bus = {
        (gpio_num_t)4, (gpio_num_t)6, (gpio_num_t)5, (gpio_num_t)13
    }; // sck, miso, mosi, cs
    bruceConfigPins.CC1101_bus = {
        (gpio_num_t)4, (gpio_num_t)6, (gpio_num_t)5, (gpio_num_t)8, (gpio_num_t)17, GPIO_NUM_NC
    }; // sck, miso, mosi, cs, gdo0, gdo2 - GDO2 is not wired on this board
    bruceConfigPins.PN532_bus = {
        (gpio_num_t)4, (gpio_num_t)6, (gpio_num_t)5, (gpio_num_t)7
    }; // sck, miso, mosi, cs - the RC522-SPI driver (RFID2) talks through these pins
    // Generic bus for the drivers without their own (Wire/Spy SPI tools, JS gpio):
    bruceConfigPins.outer_bus = bruceConfigPins.PN532_bus;

    bruceConfigPins.irTx = 18; // IR transmitter (soldered in v1)
    // IR receiver: v1 hardware has only the transmitter, but RX is enabled on
    // the free GPIO16 so an optional VS1838B receiver can be added LATER and
    // any code (e.g. the Hisense Mute that is missing from the official
    // discrete list) captured via IR > Read without a reflash. Without the
    // module fitted this is a harmless floating input until IR > Read is used.
    bruceConfigPins.irRx = 16;
    bruceConfigPins.rfTx = -1; // no single-pin RF module, the radio is the CC1101
    bruceConfigPins.rfRx = -1;
    bruceConfigPins.rfModule = CC1101_SPI_MODULE;
    bruceConfigPins.rfidModule = RC522_SPI_MODULE;
    bruceConfigPins.iButton = -1; // GPIO0 is a strapping pin here, keep 1-Wire off

    // Buzzer on GPIO14 - registered for a PASSIVE piezo element (the
    // recommended purchase). Bruce's _tone() drives it via Arduino tone()
    // (src/modules/others/audio.cpp:858); a passive piezo sounds correctly and
    // then goes silent, because tone() ends by holding LEDC duty 0 (framework
    // Tone.cpp:54-57 -> esp32-hal-ledc.c:417-419) and a capacitive piezo takes
    // no DC current. Pin is parked HIGH until the first tone.
    // WARNING: an ACTIVE low-level buzzer would latch ON after the first beep
    // (the same duty-0 hold drives it LOW = sound forever). If an active one is
    // ever fitted: Config > Set Device pins > Buzzer Pin > -1, or Config >
    // Sound off (settings.cpp:1810-1821, saved - no reflash needed).
    bruceConfigPins.buzzer = 14;
    pinMode(14, OUTPUT);
    digitalWrite(14, HIGH);

    // RC522 reset is active low. The RFID2/MFRC522 driver has no reset pin of
    // its own, so hold it de-asserted (HIGH) for the whole run; the module then
    // relies on its power-on reset.
    pinMode(15, OUTPUT);
    digitalWrite(15, HIGH);

    // Park every SPI chip select HIGH before any driver touches the bus, so a
    // noisy module cannot shift data into a neighbour while it boots.
    pinMode(TFT_CS, OUTPUT);
    digitalWrite(TFT_CS, HIGH);
    pinMode(bruceConfigPins.CC1101_bus.cs, OUTPUT);
    digitalWrite(bruceConfigPins.CC1101_bus.cs, HIGH);
    pinMode(bruceConfigPins.PN532_bus.cs, OUTPUT);
    digitalWrite(bruceConfigPins.PN532_bus.cs, HIGH);
    pinMode(bruceConfigPins.SDCARD_bus.cs, OUTPUT);
    digitalWrite(bruceConfigPins.SDCARD_bus.cs, HIGH);

    hal_buttons_init(buttonsCfg(), 6);
    pinMode(BOOT_BTN, INPUT_PULLUP); // internal pull-up; strapping pin is safe at runtime

    // Display inversion: THIS particular 1.77" ST7735S module needs it OFF.
    // Verified on hardware 21-Dec: with colorInverted=1 (Bruce's default) the
    // panel showed a white background with green text - exact image inversion
    // (black->white, orange(R21,G0,B15)->green(10,31,16)). With INVON off the
    // colours render normally. begin_tft() (src/main.cpp:255-258) applies this
    // value right after init; a saved bruceConf.json still overrides it at
    // runtime (Config > Invert Color toggles and saves).
    bruceConfig.colorInverted = 0;

    // Dark theme (user request): Bruce's defaults are already dark - black
    // background (theme.h:70, bgColor=0x0000) with the orange accent
    // (theme.h:6, DEFAULT_PRICOLOR=0xA80F). Set them explicitly so the intent
    // is documented; a saved bruceConf.json or Config > UI Theme
    // (ConfigMenu.cpp:71) still overrides at runtime (loaded later, main.cpp:501).
    bruceConfig.bgColor = 0x0000;
    bruceConfig.priColor = 0xA80F;
    bruceConfig.secColor = 0xA80F - 0x2000;

    // Onboard WS2812: start at the LED menu's 25% preset (led_control.cpp
    // setLedBrightnessConfig) instead of the shared 50% default - the LED is
    // bright and sits inside the closed case. beginLed() applies this value at
    // boot (led_control.cpp), Config > LED > LED Brightness still overrides it
    // and the choice is saved like on every other Bruce board.
    bruceConfig.ledBright = 25;
}

#ifdef WOIN_BTN_DIAG
// TEMP DIAGNOSTIC (remove after hardware verification, 27-Dec): read-only watch
// on the 4 button pins - press/release edges plus a 1 Hz level dump for the
// first 90 s after boot. digitalRead() only: it cannot interfere with
// hal_buttons_poll_6 state or bootButtonPoll. Mirrors every line to both
// consoles: the IDF log (visible on the USB-C connector) and Arduino Serial
// (UART0, not wired to USB-C but harmless if nothing listens). log_e and not
// log_i because CORE_DEBUG_LEVEL=1 compiles info-level logs out entirely.
static void woinBtnDiagLog(const char *fmt, ...) {
    char buf[128];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    log_e("%s", buf);
    Serial.println(buf);
}

static void woinBtnDiag() {
    static const int8_t pins[4] = {UP_BTN, DW_BTN, BACK_BTN, OK_BTN};
    static const char *names[4] = {"Up", "Down", "Back", "OK"};
    static bool wasDown[4] = {false, false, false, false};
    static unsigned long downAt[4] = {0, 0, 0, 0};
    static unsigned long t0 = 0;
    static unsigned long lastDump = 0;
    static bool started = false;

    if (!started) {
        started = true;
        t0 = lastDump = millis();
    }

    for (int i = 0; i < 4; i++) {
        const bool down = digitalRead(pins[i]) == LOW; // pull-up: LOW = pressed
        if (down && !wasDown[i]) {
            wasDown[i] = true;
            downAt[i] = millis();
            woinBtnDiagLog("WOIN-BTN: %s (GPIO%d) DOWN", names[i], pins[i]);
        } else if (!down && wasDown[i]) {
            wasDown[i] = false;
            woinBtnDiagLog(
                "WOIN-BTN: %s (GPIO%d) UP held=%lums", names[i], pins[i], millis() - downAt[i]
            );
        }
    }

    if (millis() - t0 < 90000 && millis() - lastDump >= 1000) {
        lastDump = millis();
        woinBtnDiagLog(
            "WOIN-BTN levels 39:%d 40:%d 41:%d 42:%d (1=idle 0=pressed)",
            digitalRead(UP_BTN), digitalRead(DW_BTN), digitalRead(BACK_BTN), digitalRead(OK_BTN)
        );
    }
}
#endif

/*********************************************************************
** Function: InputHandler
** Handles the variables PrevPress, NextPress, SelPress, AnyKeyPress and EscPress
**********************************************************************/
void InputHandler(void) {
    // 4 physical buttons (Up/Down/Back/OK on 39-42; silent no-ops while they
    // are not soldered) + the BOOT-button gesture control (GPIO0), which keeps
    // the device fully navigable until the buttons are added - no reflash then.
#ifdef WOIN_BTN_DIAG
    woinBtnDiag();
#endif
    hal_buttons_poll_6(buttonsCfg());
    bootButtonPoll();
}

#ifdef WOIN_TFT_DIAG
// TEMP DIAGNOSTIC (remove after hardware verification, 27-Dec): boot display
// test pattern. Solid fills prove the colour channels and backlight; the
// grid/frame screen proves geometry (offsets, rotation) at 16 px pitch. Runs
// from _late_setup_gpio() before the stuck-pin scan; ~12.5 s total.
static void woinTftDiag() {
    // log_e: visible at CORE_DEBUG_LEVEL=1 (log_i is compiled out there).
    log_e("WOIN-TFT-DIAG: rotation=%d colorInverted=%d", bruceConfigPins.rotation, bruceConfig.colorInverted);
#ifdef TFT_DISPLAY_FREQ
    log_e("WOIN-TFT-DIAG: freq=%uMHz (TFT_DISPLAY_FREQ)", (unsigned)(TFT_DISPLAY_FREQ / 1000000));
#else
    log_e("WOIN-TFT-DIAG: freq=library default (TFT_DISPLAY_FREQ not set)");
#endif

    const int16_t w = tft.width();
    const int16_t h = tft.height();

    // Solid fills: label colour picked to contrast with the fill, drawn with
    // the fill itself as the text background so the label stays readable.
    struct {
        uint32_t fill;
        uint32_t fg;
        const char *name;
    } fills[] = {
        {TFT_RED, TFT_WHITE, "RED"},   {TFT_GREEN, TFT_BLACK, "GREEN"},
        {TFT_BLUE, TFT_WHITE, "BLUE"}, {TFT_WHITE, TFT_BLACK, "WHITE"},
        {TFT_BLACK, TFT_WHITE, "BLACK"},
    };
    tft.setTextSize(2);
    for (uint8_t i = 0; i < 5; i++) {
        tft.fillScreen(fills[i].fill);
        tft.setTextColor(fills[i].fg, fills[i].fill);
        tft.drawCentreString(fills[i].name, w / 2, h / 2 - 8, 2);
        delay(1500);
    }

    // Geometry screen on the app background: 1 px frame + 16 px grid, corner
    // labels with pixel coordinates and centre text. tft.width()/height() make
    // it fit portrait (128x160) and landscape (160x128) alike.
    tft.fillScreen(bruceConfig.bgColor);
    tft.drawRect(0, 0, w, h, bruceConfig.priColor);
    for (int16_t x = 16; x < w; x += 16) tft.drawFastVLine(x, 0, h, bruceConfig.priColor);
    for (int16_t y = 16; y < h; y += 16) tft.drawFastHLine(0, y, w, bruceConfig.priColor);
    tft.setTextColor(bruceConfig.priColor, bruceConfig.bgColor);
    tft.setTextSize(1);
    tft.drawString("TL 0,0", 2, 2);
    tft.drawRightString(String("TR ") + (w - 1) + ",0", w - 2, 2);
    tft.drawString(String("BL 0,") + (h - 1), 2, h - 10);
    tft.drawRightString(String("BR ") + (w - 1) + "," + (h - 1), w - 2, h - 10);
    tft.setTextSize(2);
    tft.drawCentreString("TFT DIAG", w / 2, h / 2 - 16, 2);
    tft.drawCentreString(String("rot ") + bruceConfigPins.rotation, w / 2, h / 2 + 8, 2);
    tft.setTextSize(1);
    delay(5000);
    tft.fillScreen(bruceConfig.bgColor);
}
#endif

// TEMP DIAGNOSTIC (remove after hardware verification, 22-Dec): electrical test
// of the BOOT button (GPIO0) and the 4 button pins. On boot the screen asks to
// HOLD BOOT for 5 s, then shows BOOT OK (green) / BOOT DEAD (red) plus any
// button pin stuck LOW. Same facts go to the IDF console (log_e).
void _late_setup_gpio() {
#ifdef WOIN_TFT_DIAG
    woinTftDiag(); // display test pattern first, then the button scan below
#endif
    const uint8_t pins[] = {39, 40, 41, 42};
    bool stuck[4] = {false, false, false, false};
    const bool bootRestLow = digitalRead(0) == LOW;
    uint32_t t0 = millis();
    while (millis() - t0 < 1500) {
        for (int i = 0; i < 4; i++) {
            if (digitalRead(pins[i]) == LOW) stuck[i] = true;
        }
        delay(5);
    }
    String stuckStr = "";
    for (int i = 0; i < 4; i++) {
        if (stuck[i]) stuckStr += String(pins[i]) + " ";
    }
    tft.fillScreen(bruceConfig.bgColor);
    tft.setTextColor(TFT_YELLOW, bruceConfig.bgColor);
    tft.drawCentreString("HOLD BOOT 5s", tftWidth / 2, 20, 1);
    tft.setTextColor(stuckStr.length() || bootRestLow ? TFT_RED : TFT_GREEN, bruceConfig.bgColor);
    tft.drawCentreString(
        stuckStr.length() ? ("STUCK: " + stuckStr) : (bootRestLow ? "GPIO0 LOW!" : "PINS OK"),
        tftWidth / 2, 40, 1
    );

    bool sawLow = false;
    t0 = millis();
    while (millis() - t0 < 5000) {
        if (digitalRead(0) == LOW) sawLow = true;
        delay(5);
    }
    tft.fillScreen(sawLow ? TFT_GREEN : TFT_RED);
    tft.setTextColor(TFT_BLACK, sawLow ? TFT_GREEN : TFT_RED);
    tft.drawCentreString(sawLow ? "BOOT OK" : "BOOT DEAD", tftWidth / 2, tftHeight / 2 - 8, 2);
    log_e("WOIN-DIAG: bootBtn rest_low=%d saw_low=%d stuck=[%s]", bootRestLow, sawLow, stuckStr.c_str());
    delay(3000);
}