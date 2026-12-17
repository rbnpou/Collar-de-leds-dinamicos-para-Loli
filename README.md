Al mudarnos desde el gran Buenos Aires hacia CABA, los paseos de Loli, nuestra perra, tuvieron que cambiar drásticamente. Encontramos en las plazas públicas un espacio casi similar a los amplios lugares abiertos que solíamos frecuentar.
Una vez, durante un paseos al anochecer, vi un perro que tenía un collar de leds rojos y fijos. Busqué opciones de collares para comprar uno, y todos los modelos eran iguales: un color, sin animaciones, y de baja calidad. Así que hice mi propia versión pero con **leds RGB**, distintos **modos seleccionables** de animación y un **acelerómetro** para detectar la actividad de Loli y cambiar dinámicamente el comportamiento de las luces.

# 🐕 Collar de leds dinámicos para Loli

Collar LED para perro basado en **ESP32**, con detección de actividad mediante acelerómetro **MPU6050** y efectos luminosos sobre una tira de **7 LEDs WS2812B**. Funciona sin Wi-Fi ni Bluetooth: toda la interacción se hace con un **pulsador físico**, y el collar entra en *deep sleep* cuando el perro está en reposo.

> ⚠️ **Estado del proyecto:** el código está escrito pero **aún no completamente probado ya que he realizado cambios importantes (eliminé el portal cautivo que originalmente mostraba datos en tiempo real del acelerómetro)**. Revisa la sección [Advertencias](#advertencias) antes de soldar.

---

## ✨ Características

- **5 modos de luz** seleccionables con un pulsador (ciclo cerrado).
- **Detección de actividad**: reposo, caminando, corriendo y sacudida.
- **Suavizado** de la aceleración con filtro paso bajo para evitar cambios nerviosos de estado.
- **Transiciones suaves** entre efectos mediante `nblend` (cross-fade).
- **Deep sleep a los 15 min** de inactividad, con despertar por:
  - movimiento detectado por el MPU6050 (pin `INT`), o
  - pulsación del botón de modos.
- **Bajo consumo**: CPU a 80 MHz, Bluetooth desactivado, Wi-Fi nunca inicializado, giroscopio en standby, limitación de corriente de la tira a 150 mA.
- **Diagnóstico visual**: si el MPU6050 falla, los LEDs parpadean en rojo (fallo de inicialización) o naranja (fallo de lectura I²C).

---

## 💡 Modos de luz

El pulsador recorre este orden y, al llegar al final, **vuelve a Automático**:

| # | Modo | Descripción |
|---|------|-------------|
| 1 | **Automático** | Arranca aquí. El efecto depende del estado detectado: 🔵 respiración azul (reposo), 🟢→🔴 velocímetro (caminando), 🔥 fuego (corriendo), 🎉 confeti (sacudida). |
| 2 | **Arcoíris** | `fill_rainbow` con desplazamiento continuo. |
| 3 | **Fuego** | Fire2012 con array de calor y chispas aleatorias. |
| 4 | **Giratorio** | Cabeza luminosa con estela de 3 LEDs que recorre la tira (~11 posiciones/s). |
| 5 | **Latido** | Doble pulso rojo "lub-dub" cada 1,2 s. |

> Tras despertar del deep sleep, el collar **siempre arranca en Automático** (el modo no se guarda en memoria no volátil).

---

## 🧠 Lógica de detección

Umbrales de magnitud de aceleración (m/s²), configurables en el código:

| Constante | Valor | Uso |
|-----------|-------|-----|
| `umbralReposo` | 11.5 | Por encima → "Caminando" |
| `umbralCorriendo` | 20.0 | Por encima → "Corriendo" |
| `umbralSacudida` | 5.0 | Delta entre muestras → "Sacudida" (con latch de 600 ms) |
| `factorSuavizado` | 0.15 | Filtro paso bajo (`magnitudSuave`) |
| `TIEMPO_DEEP_SLEEP` | 900000 ms | 15 min en reposo (8,5–11,5 m/s²) → sleep |

---

## 🔌 Diagrama de conexiones

GitHub renderiza este diagrama automáticamente:

```mermaid
graph LR
  ESP32["ESP32-C3 MINI V1"]
  MPU["MPU6050"]
  LED["Tira WS2812B x7"]
  BTN["Pulsador NO"]
  PWR["Fuente: LiPo + regulador 5V y 3V3"]

  ESP32 -- "GPIO 8 → SDA" --> MPU
  ESP32 -- "GPIO 9 → SCL" --> MPU
  MPU -- "INT → GPIO 5" --> ESP32
  BTN -- "GPIO 4 (HIGH al pulsar)" --> ESP32
  ESP32 -- "GPIO 2 → DIN (330 Ω opcional)" --> LED

  PWR -- "5V" --> LED
  PWR -- "3V3" --> ESP32
  PWR -- "3V3" --> MPU
  PWR -- "GND común" --> ESP32
  PWR -- "GND común" --> MPU
  PWR -- "GND común" --> LED
```

### Esquema en texto

```
                       +3V3
                        │
                   ┌────┴────┐
                   │ Pulsador│  (normal abierto)
                   └────┬────┘
                        │
ESP32 GPIO 4 ───────────┘        (INPUT_PULLDOWN → HIGH al pulsar)

ESP32 GPIO 8  ─────────────────── MPU6050 SDA
ESP32 GPIO 9  ─────────────────── MPU6050 SCL
ESP32 GPIO 5  ─────────────────── MPU6050 INT   (activo-alto, wake)
ESP32 GPIO 2  ──[330 Ω]────────── WS2812B DIN

MPU6050 VCC  ── +3V3
MPU6050 AD0  ── GND        (dirección I²C 0x68)
WS2812B VCC  ── +5V
GND de TODO  ── común

Recomendado: 1000 µF entre 5V y GND de la tira (junto a los LEDs).
```

### Tabla de pines

| Pin ESP32-C3 | Destino | Notas |
|--------------|---------|-------|
| GPIO 2 | WS2812B `DIN` | LEDs de datos. Es pin de *strapping* y suele llevar LED/pull-up en la placa. Resistencia serie de 330 Ω recomendada. |
| GPIO 8 | MPU6050 `SDA` | Válido en C3 (no es pin de flash, a diferencia del ESP32 clásico). |
| GPIO 9 | MPU6050 `SCL` | Válido en C3. |
| GPIO 5 | MPU6050 `INT` | GPIO RTC (0–5). `INPUT_PULLDOWN`, activo-alto, wake. |
| GPIO 4 | Pulsador | A `3V3`. GPIO RTC. `INPUT_PULLDOWN` + debounce de 60 ms. |
| 3V3 | MPU6050 `VCC` | El MPU6050 **no** se alimenta a 5 V directamente. |
| 5V | Tira WS2812B | Usar regulador externo (la fuente de 3V3 del ESP32 no basta). |
| GND | Común | ESP32 + MPU6050 + LEDs + fuente. |

---

## 🧰 Hardware

| Cantidad | Componente |
|----------|------------|
| 1 | ESP32-C3 MINI V1 |
| 1 | MPU6050 (módulo GY-521 o chip) |
| 7 | LEDs WS2812B (tira o individuales) |
| 1 | Pulsador normal abierto |
| 1 | Batería LiPo + regulador buck/boost a 5 V y 3,3 V |
| 1 | Condensador 1000 µF (5 V–GND, junto a la tira) |
| 1 | Resistencia 330 Ω (opcional, en serie con `DIN`) |
| 1 | Level shifter 74AHCT125 (recomendado, ver advertencias) |

---

## 💻 Software

### Dependencias

- **Arduino IDE** con el core `esp32` (Espressif) **o PlatformIO**, con soporte para **ESP32-C3** (RISC-V).
- Librerías (gestor de librerías de Arduino / `lib_deps`):
  - `FastLED` **≥ 3.6** (necesario para el backend RMT en C3)
  - `Adafruit MPU6050`
  - `Adafruit Unified Sensor`

### Instalación

1. Clona el repositorio.
2. Abre `Collar-de-leds-dinamicos-para-Loli.ino` en Arduino IDE (o importa el proyecto en PlatformIO).
3. Instala las tres librerías indicadas.
4. Selecciona una placa **ESP32-C3** (p. ej. *ESP32C3 Dev Module*) y el puerto serie correspondiente. Si usas USB-JTAG nativo, habilita *USB CDC On Boot*.
5. Ajusta los pines y umbrales si hace falta (ver sección siguiente).
6. Compila y sube el firmware.

No hay portal web ni comunicación serie necesaria en funcionamiento normal. El monitor serie puede usarse para depuración si se añaden `Serial.print`.

### Ajustes habituales

En la parte superior de `Collar-de-leds-dinamicos-para-Loli.ino`:

```cpp
#define PIN_INT_MPU   5   // GPIO RTC (0-5) para la interrupción de movimiento
#define PIN_BOTON     4   // Pulsador entre GPIO y 3V3
#define I2C_SDA       8
#define I2C_SCL       9

float umbralReposo    = 11.5;
float umbralCorriendo = 20.0;
float umbralSacudida  = 5.0;
float factorSuavizado = 0.15;
```

Si cambias `PIN_INT_MPU` o `PIN_BOTON`, en **ESP32-C3** deben ser **GPIO 0, 1, 3, 4 o 5** (los únicos con dominio RTC). Evita el 0 y el 1 (strapping/serie); el 2 ya está ocupado por los LEDs y el 4 por el botón, por eso el `INT` usa el **5**. El despertar usa `esp_deep_sleep_enable_gpio_wakeup()`, **no** `ext0`/`ext1`.

---

## ⚠️ Advertencias

1. **Deep sleep en ESP32-C3:** `ext0`/`ext1` **no están disponibles**. El firmware usa `esp_deep_sleep_enable_gpio_wakeup()` con `ESP_GPIO_WAKEUP_GPIO_HIGH`, y solo funcionan como fuente de wake los **GPIO 0–5**. Con Arduino core 3.x / IDF ≥ 5.2 también existe `esp_sleep_enable_gpio_wakeup_on_hp_periph_powerdown()` (equivale a la llamada usada).
2. **Pines reservados en C3:** los GPIO **12–17** son de la flash (no usar); **18 y 19** son USB-JTAG; **6–11 y 20–21** solo despiertan de *light sleep*. El I²C en 8/9 es correcto para C3, pero **no lo sería en un ESP32 WROOM-32 clásico**.
3. **GPIO 2:** es pin de *strapping* y en muchas placas C3 lleva un LED y una resistencia de pull-up. Funciona para datos de los WS2812B, pero tenlo en cuenta si el arranque falla.
4. **Nivel lógico de la tira:** las WS2812B se alimentan a 5 V y esperan datos a ~5 V. El C3 saca 3,3 V; suele funcionar, pero para mayor fiabilidad usa un **level shifter 74AHCT125** o alimenta la tira a 3,3 V con menos brillo.
5. **GND común:** imprescindible unir las masas de ESP32-C3, MPU6050, tira y fuente.
6. **Corriente:** el límite de firmware es 150 mA a 5 V. Con 7 LEDs al máximo brillo (`BRIGHTNESS 30`) estás lejos del límite, pero dimensiona el regulador.
7. **Dirección I²C:** el código usa `0x68`. Si el pin `AD0` del MPU6050 está alto, la dirección pasa a `0x69` y el sensor no responderá (verás el parpadeo rojo).
8. **Pulsador activo-alto:** el botón va a `3V3` porque el wake dispara por nivel HIGH. Cablearlo a GND requiere invertir la lógica y cambiar `ESP_GPIO_WAKEUP_GPIO_HIGH` por `ESP_GPIO_WAKEUP_GPIO_LOW`.
9. **Sin persistencia de modo:** tras un deep sleep se vuelve al modo Automático. Si quieres recordar el modo, guarda `modoActual` con `Preferences`.

---

## 🗂️ Estructura

```
.
├── Collar-de-leds-dinamicos-para-Loli.ino   # Firmware completo (setup + loop + efectos)
└── README.md               # Este documento
```

El firmware está organizado en bloques:

- `mpuWrite` / `mpuRead` / `configurarInterruptMovimiento` — acceso directo a registros del MPU6050.
- `dormir()` — configura el wake por movimiento/botón y entra en deep sleep.
- `procesarBoton()` — debounce y avance de modo.
- `efectoFuego`, `efectoGiratorio`, `efectoLatido`, `efectoAutomatico` — generación de efectos en `ledsDestino`.
- `setup()` / `loop()` — inicialización y ciclo principal (~50 fps).

---

## 🚧 Mejoras pendientes

- [ ] Probar en hardware real y ajustar umbrales.
- [ ] Persistir el modo seleccionado en NVS (`Preferences`).
- [ ] Hacer que el pulsado que despierta también avance de modo.
- [ ] Usar el *cycle mode* del MPU6050 para reducir consumo durante el sueño.
- [ ] Añadir un botón físico de "reinicio de calibración".
- [ ] Crear una carcasa impresa en 3D.

---

## 📄 Licencia

Este proyecto se distribuye bajo la licencia MIT. Siéntete libre de adaptarlo y mejorarlo. Solo recuerda mencionarme como autor ☺
