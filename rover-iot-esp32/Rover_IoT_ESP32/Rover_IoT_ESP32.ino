/*
  ==========================================================================
   ROVER IoT DE INSPECCION AMBIENTAL Y SEGURIDAD
   Materia: Tecnologias Emergentes - ITSZ
   Autor: Hector Ramiro Molina

   Placa: ESP32 Dev Module (ALKS ESP32)
   Nube : Firebase Realtime Database
   Driver de motores: L293D (puente H del kit RexQualis)

   Sensores: HC-SR04 (distancia), MQ-2 (gas/humo), DHT11 (temp/humedad),
             fotorresistencia (luz)
   Actuadores: 2 motores DC, servo SG90, buzzer activo, faros LED,
               LED RGB de estado, LCD 1602

   Librerias que hay que instalar (Gestor de librerias de Arduino IDE):
     - "Firebase Arduino Client Library for ESP8266 and ESP32" (Mobizt)
     - "DHT sensor library" (Adafruit)  + "Adafruit Unified Sensor"
     - "ESP32Servo" (Kevin Harrington)
     - LiquidCrystal ya viene incluida con Arduino IDE
  ==========================================================================
*/

#include <WiFi.h>
#include <time.h>
#include <Firebase_ESP_Client.h>
#include <DHT.h>
#include <ESP32Servo.h>
#include <LiquidCrystal.h>

// ======================= 1. DATOS QUE TU CAMBIAS ==========================
#define WIFI_SSID        "TU_RED_WIFI"          // solo redes de 2.4 GHz
#define WIFI_PASSWORD    "TU_CONTRASENA_WIFI"
#define DATABASE_URL     "https://TU-PROYECTO-default-rtdb.firebaseio.com/"
#define DATABASE_SECRET  "TU_DATABASE_SECRET"   // Configuracion > Cuentas de servicio > Secretos de la base de datos

// ======================= 2. PINES (NO CAMBIAR SI ARMAS IGUAL) =============
// L293D
#define PIN_EN      32   // EN1 (pin 1) y EN2 (pin 9) del L293D unidos -> velocidad PWM
#define PIN_IN1     26   // pin 2 del L293D  (motor izquierdo)
#define PIN_IN2     27   // pin 7 del L293D  (motor izquierdo)
#define PIN_IN3     14   // pin 10 del L293D (motor derecho)
#define PIN_IN4     25   // pin 15 del L293D (motor derecho)
// Sensores
#define PIN_TRIG     5   // HC-SR04 Trig
#define PIN_ECHO    39   // HC-SR04 Echo (pasa por divisor 1k / 2k)  -> pin VN
#define PIN_DHT      4   // DHT11 Data
#define PIN_GAS     34   // MQ-2 AO (pasa por divisor 10k / 10k)
#define PIN_LUZ     35   // fotorresistencia (divisor con 10k)
// Actuadores
#define PIN_SERVO   13
#define PIN_BUZZER  23
#define PIN_FAROS   33   // LEDs blancos/amarillos de los faros
#define PIN_RGB_R   15   // LED RGB pata roja
#define PIN_RGB_G    2   // LED RGB pata verde
// LCD 1602 (modo 4 bits, sin adaptador I2C)
#define LCD_RS      19
#define LCD_E       21
#define LCD_D4      22
#define LCD_D5      18
#define LCD_D6      17
#define LCD_D7      16

// ======================= 3. OBJETOS ======================================
DHT dht(PIN_DHT, DHT11);
Servo servoRadar;
LiquidCrystal lcd(LCD_RS, LCD_E, LCD_D4, LCD_D5, LCD_D6, LCD_D7);

FirebaseData fbdo;        // para mandar datos
FirebaseData stream;      // para escuchar los comandos de la app
FirebaseAuth auth;
FirebaseConfig config;

// ======================= 4. VARIABLES ====================================
// Lecturas
float temperatura = 0, humedad = 0;
int   distancia_cm = 400;
int   nivel_gas = 0;      // 0 - 100 %
int   nivel_luz = 0;      // 0 - 100 %
bool  estado_alarma = false;

// Control (llegan desde la app web)
volatile bool hayComando = false;
String comando = "STOP";          // ADELANTE, ATRAS, IZQUIERDA, DERECHA, STOP
String modo = "manual";           // manual / auto
int velocidad   = 200;            // 0 - 255
int umbral_gas  = 40;             // % para alarma de gas
int umbral_dist = 20;             // cm para frenar / alarma
int umbral_luz  = 30;             // % debajo del cual se encienden los faros

String movimientoActual = "STOP";
bool firebaseListo = false;

// Tiempos
unsigned long tDistancia = 0, tSensores = 0, tNube = 0, tHistorial = 0, tLCD = 0, tBuzzer = 0;
int pantallaLCD = 0;
bool buzzerOn = false;

// ======================= 5. MOTORES ======================================
void motores(int in1, int in2, int in3, int in4) {
  digitalWrite(PIN_IN1, in1);
  digitalWrite(PIN_IN2, in2);
  digitalWrite(PIN_IN3, in3);
  digitalWrite(PIN_IN4, in4);
}

void mover(const String &mov) {
  movimientoActual = mov;
  analogWrite(PIN_EN, mov == "STOP" ? 0 : velocidad);
  if      (mov == "ADELANTE")  motores(HIGH, LOW,  HIGH, LOW);
  else if (mov == "ATRAS")     motores(LOW,  HIGH, LOW,  HIGH);
  else if (mov == "IZQUIERDA") motores(LOW,  HIGH, HIGH, LOW);   // gira sobre su eje
  else if (mov == "DERECHA")   motores(HIGH, LOW,  LOW,  HIGH);
  else                         motores(LOW,  LOW,  LOW,  LOW);   // STOP
}

// ======================= 6. SENSORES =====================================
int medirDistancia() {
  digitalWrite(PIN_TRIG, LOW);
  delayMicroseconds(2);
  digitalWrite(PIN_TRIG, HIGH);
  delayMicroseconds(10);
  digitalWrite(PIN_TRIG, LOW);
  long duracion = pulseIn(PIN_ECHO, HIGH, 25000);   // max ~4 m
  if (duracion == 0) return 400;                     // sin eco = camino libre
  return (int)(duracion * 0.0343 / 2.0);
}

int leerPorcentaje(int pin) {
  long suma = 0;
  for (int i = 0; i < 10; i++) { suma += analogRead(pin); delay(2); }
  return map(suma / 10, 0, 4095, 0, 100);
}

void leerSensores() {
  nivel_gas = leerPorcentaje(PIN_GAS);
  nivel_luz = leerPorcentaje(PIN_LUZ);

  float t = dht.readTemperature();
  float h = dht.readHumidity();
  if (!isnan(t) && !isnan(h)) { temperatura = t; humedad = h; }
}

// ======================= 7. INDICADORES ==================================
void actualizarIndicadores() {
  // Faros automaticos
  digitalWrite(PIN_FAROS, nivel_luz < umbral_luz ? HIGH : LOW);

  // LED RGB: verde = todo bien, rojo = alerta
  digitalWrite(PIN_RGB_R, estado_alarma ? HIGH : LOW);
  digitalWrite(PIN_RGB_G, estado_alarma ? LOW : HIGH);

  // Buzzer: pitidos cuando hay alarma
  if (estado_alarma) {
    if (millis() - tBuzzer > 250) {
      tBuzzer = millis();
      buzzerOn = !buzzerOn;
      digitalWrite(PIN_BUZZER, buzzerOn ? HIGH : LOW);
    }
  } else {
    buzzerOn = false;
    digitalWrite(PIN_BUZZER, LOW);
  }
}

void actualizarLCD() {
  lcd.clear();
  if (pantallaLCD == 0) {
    lcd.setCursor(0, 0);
    lcd.print("D:"); lcd.print(distancia_cm); lcd.print("cm G:"); lcd.print(nivel_gas); lcd.print("%");
    lcd.setCursor(0, 1);
    lcd.print(modo == "auto" ? "AUTO " : "MAN  ");
    lcd.print(estado_alarma ? "ALERTA!" : movimientoActual);
  } else if (pantallaLCD == 1) {
    lcd.setCursor(0, 0);
    lcd.print("T:"); lcd.print(temperatura, 1); lcd.print("C H:"); lcd.print((int)humedad); lcd.print("%");
    lcd.setCursor(0, 1);
    lcd.print("Luz:"); lcd.print(nivel_luz); lcd.print("%");
  } else {
    lcd.setCursor(0, 0);
    lcd.print(WiFi.status() == WL_CONNECTED ? "WiFi OK" : "Sin WiFi");
    lcd.print(firebaseListo ? " Nube OK" : "");
    lcd.setCursor(0, 1);
    lcd.print(WiFi.localIP());
  }
  pantallaLCD = (pantallaLCD + 1) % 3;
}

// ======================= 8. MODO AUTONOMO ================================
int mirarHacia(int angulo) {
  servoRadar.write(angulo);
  delay(350);
  return medirDistancia();
}

void modoAutonomo() {
  if (distancia_cm > umbral_dist) {
    mover("ADELANTE");
    return;
  }
  // Obstaculo: frenar, retroceder y buscar el lado mas libre
  mover("STOP");
  delay(150);
  mover("ATRAS");
  delay(300);
  mover("STOP");

  int izq = mirarHacia(160);
  int der = mirarHacia(20);
  servoRadar.write(90);
  delay(200);

  mover(izq > der ? "IZQUIERDA" : "DERECHA");
  delay(400);
  mover("STOP");
}

// ======================= 9. FIREBASE =====================================
void aplicarCampo(FirebaseJson *json, const char *campo) {
  FirebaseJsonData r;
  json->get(r, campo);
  if (!r.success) return;
  String c = campo;
  if      (c == "comando")     comando = r.stringValue;
  else if (c == "modo")        modo = r.stringValue;
  else if (c == "velocidad")   velocidad = constrain(r.intValue, 0, 255);
  else if (c == "umbral_gas")  umbral_gas = r.intValue;
  else if (c == "umbral_dist") umbral_dist = r.intValue;
  else if (c == "umbral_luz")  umbral_luz = r.intValue;
}

// Se ejecuta cada vez que la app cambia algo en /rover/control
void alRecibirControl(FirebaseStream data) {
  String ruta = data.dataPath();
  if (data.dataType() == "json") {
    FirebaseJson *json = data.to<FirebaseJson *>();
    const char *campos[] = {"comando", "modo", "velocidad", "umbral_gas", "umbral_dist", "umbral_luz"};
    for (const char *c : campos) aplicarCampo(json, c);
  } else {
    if      (ruta == "/comando")     comando = data.to<String>();
    else if (ruta == "/modo")        modo = data.to<String>();
    else if (ruta == "/velocidad")   velocidad = constrain(data.to<int>(), 0, 255);
    else if (ruta == "/umbral_gas")  umbral_gas = data.to<int>();
    else if (ruta == "/umbral_dist") umbral_dist = data.to<int>();
    else if (ruta == "/umbral_luz")  umbral_luz = data.to<int>();
  }
  hayComando = true;
}

void alPerderStream(bool timeout) {
  if (timeout) Serial.println("Stream: reconectando...");
}

void subirSensores() {
  FirebaseJson json;
  json.set("temperatura", temperatura);
  json.set("humedad", humedad);
  json.set("distancia_cm", distancia_cm);
  json.set("nivel_gas", nivel_gas);
  json.set("nivel_luz", nivel_luz);
  json.set("estado_alarma", estado_alarma);
  json.set("movimiento", movimientoActual);
  json.set("modo", modo);
  json.set("ip", WiFi.localIP().toString());
  json.set("ts", (int)time(nullptr));

  if (!Firebase.RTDB.updateNode(&fbdo, "/rover/sensores", &json)) {
    Serial.print("Error al subir: ");
    Serial.println(fbdo.errorReason());
  }
}

void subirHistorial() {
  FirebaseJson json;
  json.set("temperatura", temperatura);
  json.set("humedad", humedad);
  json.set("distancia_cm", distancia_cm);
  json.set("nivel_gas", nivel_gas);
  json.set("nivel_luz", nivel_luz);
  json.set("estado_alarma", estado_alarma);
  json.set("ts", (int)time(nullptr));
  Firebase.RTDB.pushJSON(&fbdo, "/rover/historial", &json);
}

// ======================= 10. SETUP =======================================
void setup() {
  Serial.begin(115200);

  pinMode(PIN_IN1, OUTPUT); pinMode(PIN_IN2, OUTPUT);
  pinMode(PIN_IN3, OUTPUT); pinMode(PIN_IN4, OUTPUT);
  pinMode(PIN_EN, OUTPUT);
  pinMode(PIN_TRIG, OUTPUT); pinMode(PIN_ECHO, INPUT);
  pinMode(PIN_BUZZER, OUTPUT); pinMode(PIN_FAROS, OUTPUT);
  pinMode(PIN_RGB_R, OUTPUT); pinMode(PIN_RGB_G, OUTPUT);
  analogReadResolution(12);
  mover("STOP");

  lcd.begin(16, 2);
  lcd.print("Rover IoT ITSZ");
  lcd.setCursor(0, 1);
  lcd.print("Conectando WiFi");

  dht.begin();

  servoRadar.setPeriodHertz(50);
  servoRadar.attach(PIN_SERVO, 500, 2400);
  servoRadar.write(90);

  // WiFi
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  Serial.print("Conectando a WiFi");
  int intentos = 0;
  while (WiFi.status() != WL_CONNECTED && intentos < 40) {
    delay(500);
    Serial.print(".");
    intentos++;
  }
  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("Conectado. IP: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("Sin WiFi: el rover funciona solo en modo local.");
  }

  // Hora real (Mexico, UTC-6)
  configTime(-6 * 3600, 0, "pool.ntp.org", "time.nist.gov");

  // Firebase
  config.database_url = DATABASE_URL;
  config.signer.tokens.legacy_token = DATABASE_SECRET;
  Firebase.reconnectWiFi(true);
  Firebase.begin(&config, &auth);

  if (Firebase.RTDB.beginStream(&stream, "/rover/control")) {
    Firebase.RTDB.setStreamCallback(&stream, alRecibirControl, alPerderStream);
    firebaseListo = true;
    Serial.println("Firebase listo, escuchando /rover/control");
  } else {
    Serial.print("Error de Firebase: ");
    Serial.println(stream.errorReason());
  }

  lcd.clear();
  lcd.print("Calentando MQ-2");
  lcd.setCursor(0, 1);
  lcd.print(WiFi.localIP());
  delay(2000);
}

// ======================= 11. LOOP ========================================
void loop() {
  // Seguridad: sin WiFi el rover se detiene
  if (WiFi.status() != WL_CONNECTED && movimientoActual != "STOP" && modo == "manual") {
    mover("STOP");
  }

  // Distancia cada 100 ms (para frenar a tiempo); los demas sensores cada 2 s
  if (millis() - tDistancia > 100) {
    tDistancia = millis();
    distancia_cm = medirDistancia();
  }
  if (millis() - tSensores > 2000) {
    tSensores = millis();
    leerSensores();
  }
  estado_alarma = (nivel_gas >= umbral_gas) || (distancia_cm <= umbral_dist);

  // Movimiento
  if (modo == "auto") {
    modoAutonomo();
  } else {
    if (hayComando) {
      hayComando = false;
      mover(comando);
    }
    // Freno de emergencia aunque estes en manual
    if (movimientoActual == "ADELANTE" && distancia_cm <= umbral_dist / 2) {
      mover("STOP");
    }
  }

  actualizarIndicadores();

  // Pantalla cada 2 s
  if (millis() - tLCD > 2000) {
    tLCD = millis();
    actualizarLCD();
  }

  // Nube: datos en vivo cada 2 s, historial cada 30 s
  if (Firebase.ready()) {
    if (millis() - tNube > 2000) {
      tNube = millis();
      subirSensores();
    }
    if (millis() - tHistorial > 30000) {
      tHistorial = millis();
      subirHistorial();
    }
  }
}
