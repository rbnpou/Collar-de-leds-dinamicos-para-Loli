#include <Arduino.h>
#include <esp32-hal-bt.h>      // btStop()
#include <FastLED.h>
#include <Wire.h>
#include <Adafruit_MPU6050.h>
#include <Adafruit_Sensor.h>
#include <esp_sleep.h>
#include <math.h>

// --- Configuración FastLED ---
#define LED_PIN     2
#define NUM_LEDS    7
#define BRIGHTNESS  30
#define LED_TYPE    WS2812B
#define COLOR_ORDER GRB

CRGB leds[NUM_LEDS];         // Tira física real
CRGB ledsDestino[NUM_LEDS];  // Tira virtual para transiciones

// --- Configuración MPU6050 ---
#define I2C_SDA      8
#define I2C_SCL      9
#define MPU_ADDR     0x68
#define PIN_INT_MPU   5      // ESP32-C3: solo GPIO 0-5 pueden despertar de deep sleep
                             // (2=LED, 4=botón, 8/9=I2C; por eso queda libre el 5)

// --- Pulsador de modos ---
#define PIN_BOTON    4       // GPIO RTC. Pulsador entre este pin y 3V3 (activo-alto)

Adafruit_MPU6050 mpu;
bool mpuOk = false;

// Registros del MPU6050 usados para despertar por movimiento
#define MPU_REG_CONFIG        0x1A
#define MPU_REG_MOT_THR       0x35
#define MPU_REG_MOT_DUR       0x36
#define MPU_REG_INT_PIN_CFG   0x37
#define MPU_REG_INT_ENABLE    0x38
#define MPU_REG_INT_STATUS    0x3A
#define MPU_REG_MOT_DET_CTRL  0x69

// --- Umbrales (m/s^2) ---
float umbralReposo     = 11.5;
float umbralCorriendo  = 20.0;
float umbralSacudida   = 5.0;

// --- Variables Globales y Suavizado ---
float magnitudActual   = 9.8;
float magnitudAnterior = 9.8;
float magnitudSuave    = 9.8;   // Variable filtrada para evitar saltos nerviosos
float factorSuavizado  = 0.15;  // Menor = más suave/lento. Mayor = más reactivo.

// Estado clasificado (enum: evita String y comparaciones de punteros)
enum Estado { REPOSO, CAMINANDO, CORRIENDO, SACUDIDA };
Estado estadoActual = REPOSO;

// --- Modos de luz (el pulsador recorre este orden y vuelve a AUTOMATICO) ---
enum Modo {
  MODO_AUTOMATICO = 0,
  MODO_ARCOIRIS,
  MODO_FUEGO,
  MODO_GIRATORIO,
  MODO_LATIDO,
  NUM_MODOS
};
Modo modoActual = MODO_AUTOMATICO;   // Arranca en automático

// --- Temporizadores ---
unsigned long tiempoInactividad = 0;
const unsigned long TIEMPO_DEEP_SLEEP = 900000;  // 15 min
const unsigned long DURACION_SACUDIDA = 600;     // ms que dura el efecto confeti
unsigned long tiempoSacudida = 0;

// --- Efectos ---
uint8_t indiceColor = 0;
byte heat[NUM_LEDS];                 // para Fire2012
const uint8_t COOLING  = 55;
const uint8_t SPARKING = 120;

const unsigned long DEBOUNCE_BOTON = 60;
bool botonAnterior = false;
unsigned long ultimoCambioBoton = 0;

// ============================================================
// Accesos directos a registros del MPU6050
// ============================================================
void mpuWrite(uint8_t reg, uint8_t valor) {
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(reg);
  Wire.write(valor);
  Wire.endTransmission();
}

uint8_t mpuRead(uint8_t reg) {
  Wire.beginTransmission(MPU_ADDR);
  Wire.write(reg);
  Wire.endTransmission(false);
  Wire.requestFrom((uint8_t)MPU_ADDR, 1);
  return Wire.available() ? Wire.read() : 0;
}

// Activa/desactiva la interrupción de movimiento del MPU6050.
// Cuando está activa, el pin INT queda en HIGH (con latch) y despierta al ESP32.
void configurarInterruptMovimiento(bool activar) {
  if (!mpuOk) return;

  mpuWrite(MPU_REG_INT_ENABLE, 0x00);  // Desactivar antes de configurar
  mpuRead(MPU_REG_INT_STATUS);         // Leer limpia el latch y los flags

  if (activar) {
    mpuWrite(MPU_REG_CONFIG,       0x06);  // DLPF 5 Hz: estable para detectar movimiento
    mpuWrite(MPU_REG_MOT_THR,      25);    // 25 * 2 mg = 50 mg de umbral
    mpuWrite(MPU_REG_MOT_DUR,      1);     // 1 ms sobre el umbral
    mpuWrite(MPU_REG_MOT_DET_CTRL, 0x00);
    mpuWrite(MPU_REG_INT_PIN_CFG,  0x80);  // LATCH_INT_EN: INT se mantiene hasta leer INT_STATUS
    mpuWrite(MPU_REG_INT_ENABLE,   0x40);  // MOT_EN (bit 6)
  } else {
    // Modo normal: mejor ancho de banda para seguir el movimiento del perro
    mpu.setFilterBandwidth(MPU6050_BAND_21_HZ);
  }
}

// ============================================================
// Deep sleep: despierta por movimiento (MPU INT) O por pulsador
// ============================================================
void dormir() {
  fill_solid(leds, NUM_LEDS, CRGB::Black);
  FastLED.show();
  delay(50);

  configurarInterruptMovimiento(true);   // El MPU6050 se queda vigilando

  // ESP32-C3 NO soporta ext0/ext1 en deep sleep: usa GPIO wakeup.
  // Solo válidos GPIO 0-5 (RTC). Con core 3.x también existe
  // esp_sleep_enable_gpio_wakeup_on_hp_periph_powerdown(mascaraWake, ESP_GPIO_WAKEUP_GPIO_HIGH).
  uint64_t mascaraWake = (1ULL << PIN_INT_MPU) | (1ULL << PIN_BOTON);
  esp_deep_sleep_enable_gpio_wakeup(mascaraWake, ESP_GPIO_WAKEUP_GPIO_HIGH);
  esp_deep_sleep_start();                // No hay retorno: al despertar se ejecuta setup()
}

// Parpadeo de diagnóstico cuando el sensor falla
void parpadeoError(CRGB color) {
  static unsigned long tiempo = 0;
  static bool encendido = false;
  if (millis() - tiempo >= 250) {
    tiempo = millis();
    encendido = !encendido;
    fill_solid(leds, NUM_LEDS, encendido ? color : CRGB::Black);
    FastLED.show();
  }
}

// ============================================================
// Pulsador: avanza al siguiente modo y vuelve a AUTOMATICO al final
// ============================================================
void procesarBoton() {
  bool pulsado = (digitalRead(PIN_BOTON) == HIGH);

  if (pulsado != botonAnterior && (millis() - ultimoCambioBoton) > DEBOUNCE_BOTON) {
    ultimoCambioBoton = millis();
    botonAnterior = pulsado;

    if (pulsado) {  // flanco de subida
      modoActual = (Modo)((modoActual + 1) % NUM_MODOS);
      indiceColor = 0;
      fill_solid(leds, NUM_LEDS, CRGB::White);  // feedback visual inmediato
      FastLED.show();
    }
  }
}

// ============================================================
// EFECTOS
// ============================================================

// Fuego estilo Fire2012 (compartido por modo FUEGO y por "Corriendo")
void efectoFuego() {
  for (uint8_t i = 0; i < NUM_LEDS; i++) {
    heat[i] = qsub8(heat[i], random8(0, COOLING));
  }
  for (uint8_t i = NUM_LEDS - 1; i >= 2; i--) {
    heat[i] = (heat[i - 1] + heat[i - 2] + heat[i - 2]) / 3;
  }
  if (random8() < SPARKING) {
    uint8_t chispa = random8(NUM_LEDS);
    heat[chispa] = qadd8(heat[chispa], random8(160, 255));
  }
  for (uint8_t i = 0; i < NUM_LEDS; i++) {
    ledsDestino[i] = HeatColor(heat[i]);
  }
}

// Giratorio: una cabeza luminosa con estela que recorre la tira
void efectoGiratorio() {
  uint8_t cabeza = (millis() / 90) % NUM_LEDS;  // ~11 posiciones por segundo
  fill_solid(ledsDestino, NUM_LEDS, CRGB::Black);
  for (uint8_t d = 0; d < 3; d++) {
    uint8_t i = (cabeza + NUM_LEDS - d) % NUM_LEDS;
    ledsDestino[i] = CHSV(160 - d * 20, 255, 255 - d * 75);
  }
}

// Latido: dos pulsos cortos ("lub-dub") en rojo
uint8_t pulso(float centro, float ancho, float t) {
  float d = fabsf(t - centro);
  return (d < ancho) ? (uint8_t)(255.0f * (1.0f - d / ancho)) : 0;
}

void efectoLatido() {
  const unsigned long PERIODO = 1200;  // ms por latido completo
  float t = (millis() % PERIODO) / (float)PERIODO;

  uint8_t lub  = pulso(0.10f, 0.07f, t);
  uint8_t dub  = (uint8_t)(pulso(0.30f, 0.09f, t) * 0.6f);
  uint8_t brillo = max(lub, dub);

  fill_solid(ledsDestino, NUM_LEDS, CHSV(0, 255, brillo));  // rojo corazón
}

// Modo automático: el efecto depende del estado del perro
void efectoAutomatico() {
  if (estadoActual == CORRIENDO) {
    efectoFuego();
  }
  else if (estadoActual == SACUDIDA) {
    // Confeti (latch de 600 ms, antes duraba un solo frame)
    fadeToBlackBy(ledsDestino, NUM_LEDS, 40);
    ledsDestino[random8(NUM_LEDS)] += CHSV(random8(), 255, 255);
  }
  else if (estadoActual == CAMINANDO) {
    // Velocímetro suave: de verde (96) a rojo (0)
    int magEntero = (int)(magnitudSuave * 10.0f);
    int repEntero = (int)(umbralReposo * 10.0f);
    int corEntero = (int)(umbralCorriendo * 10.0f);
    uint8_t matiz = constrain(map(magEntero, repEntero, corEntero, 96, 0), 0, 96);
    fill_solid(ledsDestino, NUM_LEDS, CHSV(matiz, 255, 255));
  }
  else {
    // Reposo: respiración azul
    uint8_t brilloRespiracion = beatsin8(15, 5, 40);
    fill_solid(ledsDestino, NUM_LEDS, CHSV(160, 255, brilloRespiracion));
  }
}

// ============================================================
// SETUP
// ============================================================
void setup() {
  btStop();                  // Bluetooth apagado
  setCpuFrequencyMhz(80);    // WiFi nunca se inicializa -> permanece apagado
  delay(100);

  FastLED.addLeds<LED_TYPE, LED_PIN, COLOR_ORDER>(leds, NUM_LEDS).setCorrection(TypicalLEDStrip);
  FastLED.setMaxPowerInVoltsAndMilliamps(5, 150);
  FastLED.setBrightness(BRIGHTNESS);

  fill_solid(leds, NUM_LEDS, CRGB::Black);
  fill_solid(ledsDestino, NUM_LEDS, CRGB::Black);
  FastLED.show();

  pinMode(PIN_INT_MPU, INPUT_PULLDOWN);  // INT del MPU6050 es activo-alto
  pinMode(PIN_BOTON,   INPUT_PULLDOWN);  // Pulsador a 3V3 -> HIGH al pulsar
  botonAnterior = (digitalRead(PIN_BOTON) == HIGH);

  Wire.begin(I2C_SDA, I2C_SCL);
  mpuOk = mpu.begin();

  if (mpuOk) {
    mpu.setAccelerometerRange(MPU6050_RANGE_4_G);
    mpu.setGyroStandby(true, true, true);
    configurarInterruptMovimiento(false);  // Despiertos no necesitamos la interrupción
  }

  tiempoInactividad = millis();
}

// ============================================================
// LOOP
// ============================================================
void loop() {
  procesarBoton();  // Funciona incluso si el sensor falló

  if (!mpuOk) {
    parpadeoError(CRGB::Red);   // No dormir: queremos que se vea el fallo
    delay(20);
    return;
  }

  sensors_event_t a, g, temp;
  if (!mpu.getEvent(&a, &g, &temp)) {
    parpadeoError(CRGB::Orange);
    delay(20);
    return;
  }

  // --- LECTURA Y FILTRADO ---
  magnitudAnterior = magnitudActual;

  float ax = a.acceleration.x;
  float ay = a.acceleration.y;
  float az = a.acceleration.z;
  magnitudActual = sqrtf(ax * ax + ay * ay + az * az);

  // Filtro matemático de paso bajo
  magnitudSuave = (magnitudActual * factorSuavizado) + (magnitudSuave * (1.0f - factorSuavizado));

  float deltaMag = fabsf(magnitudActual - magnitudAnterior);

  // --- AUTO-APAGADO ---
  // Aplica en cualquier modo. Ahora usa el mismo umbral que el estado "Reposo".
  if (magnitudSuave > 8.5f && magnitudSuave < umbralReposo) {
    if (millis() - tiempoInactividad > TIEMPO_DEEP_SLEEP) {
      dormir();
    }
  } else {
    tiempoInactividad = millis();
  }

  // --- LÓGICA DE ESTADOS con latch para "Sacudida" ---
  if (deltaMag > umbralSacudida && magnitudSuave < umbralCorriendo) {
    tiempoSacudida = millis();
  }

  if (magnitudSuave > umbralCorriendo) {
    estadoActual = CORRIENDO;
  } else if (millis() - tiempoSacudida < DURACION_SACUDIDA) {
    estadoActual = SACUDIDA;
  } else if (magnitudSuave > umbralReposo) {
    estadoActual = CAMINANDO;
  } else {
    estadoActual = REPOSO;
  }

  // --- SELECCIÓN DE EFECTO SEGÚN MODO ---
  switch (modoActual) {
    case MODO_ARCOIRIS:
      fill_rainbow(ledsDestino, NUM_LEDS, indiceColor++, 35);
      break;

    case MODO_FUEGO:
      efectoFuego();
      break;

    case MODO_GIRATORIO:
      efectoGiratorio();
      break;

    case MODO_LATIDO:
      efectoLatido();
      break;

    case MODO_AUTOMATICO:
    default:
      efectoAutomatico();
      break;
  }

  // --- MOTOR DE TRANSICIÓN GLOBAL (CROSS-FADE) ---
  nblend(leds, ledsDestino, NUM_LEDS, 25);

  FastLED.show();
  delay(20);  // ~50 cuadros por segundo
}
