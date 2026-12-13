/*
  ==========================================================================
   ROVER IoT DE INSPECCION AMBIENTAL Y SEGURIDAD - GIROS DE 90 GRADOS
   Placa: ESP32 Dev Module (ALKS ESP32)
   Nube : Firebase Realtime Database
   Driver de motores: modulo L298N (puente H)

   Sensores: HC-SR04 (distancia), MQ-2 (gas/humo), DHT11 (temp/humedad),
             fotorresistencia (luz)
   Actuadores: 2 motores DC, buzzer activo, LED RGB de estado
  ==========================================================================
*/

#include <WiFi.h>
#include <time.h>
#include <Firebase_ESP_Client.h>
#include <DHT.h>

// ======================= 1. CONFIGURACION ================================
#define WIFI_SSID        "TU_RED_WIFI"          // solo redes de 2.4 GHz
#define WIFI_PASSWORD    "TU_CONTRASENA_WIFI"
#define DATABASE_URL     "https://TU-PROYECTO-default-rtdb.firebaseio.com/"
#define DATABASE_SECRET  "TU_DATABASE_SECRET"   // Configuracion > Cuentas de servicio > Secretos de la base de datos

// ======================= 2. PINES ========================================
// L298N
#define PIN_EN      32   // ENA y ENB del L298N (sin jumpers), los dos al D32
#define PIN_IN1     26
#define PIN_IN2     27
#define PIN_IN3     14
#define PIN_IN4     25
// Sensores
#define PIN_TRIG     5
#define PIN_ECHO    39
#define PIN_DHT      4
#define PIN_GAS     34
#define PIN_LUZ     35
// Actuadores
#define PIN_BUZZER  23
#define PIN_RGB_R   15
#define PIN_RGB_G    2

// ======================= 3. OBJETOS ======================================
DHT dht(PIN_DHT, DHT11);

FirebaseData fbdo;
FirebaseData stream;
FirebaseAuth auth;
FirebaseConfig config;

// ======================= 4. VARIABLES ====================================
float temperatura = 0, humedad = 0;
int   distancia_cm = 400;
int   nivel_gas = 0;
int   nivel_luz = 0;
bool  estado_alarma = false;

String comando = "STOP";
String modo = "manual";
int    velocidad   = 200;
int    umbral_gas  = 40;
int    umbral_dist = 20;
int    umbral_luz  = 30;

String movimientoActual = "STOP";
bool   firebaseListo = false;

bool verDistancia = false;
unsigned long tDebug = 0;
unsigned long tDistancia = 0, tSensores = 0, tNube = 0, tHistorial = 0, tBuzzer = 0;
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
  else if (mov == "IZQUIERDA") motores(LOW,  HIGH, HIGH, LOW);
  else if (mov == "DERECHA")   motores(HIGH, LOW,  LOW,  HIGH);
  else                         motores(LOW,  LOW,  LOW,  LOW);
}

// ======================= 6. SENSORES =====================================
int medirDistancia() {
  digitalWrite(PIN_TRIG, LOW);
  delayMicroseconds(2);
  digitalWrite(PIN_TRIG, HIGH);
  delayMicroseconds(10);
  digitalWrite(PIN_TRIG, LOW);
  long duracion = pulseIn(PIN_ECHO, HIGH, 25000);
  if (duracion == 0) return 400;
  return (int)(duracion * 0.0343 / 2.0);
}

int leerPorcentaje(int pin) {
  long suma = 0;
  for (int i = 0; i < 10; i++) {
    suma += analogRead(pin);
    delay(2);
  }
  return map(suma / 10, 0, 4095, 0, 100);
}

void leerSensores() {
  nivel_gas = leerPorcentaje(PIN_GAS);
  nivel_luz = leerPorcentaje(PIN_LUZ);

  float t = dht.readTemperature();
  float h = dht.readHumidity();
  if (!isnan(t) && !isnan(h)) {
    temperatura = t;
    humedad = h;
  }
}

// ======================= 7. INDICADORES ==================================
void actualizarIndicadores() {
  digitalWrite(PIN_RGB_R, estado_alarma ? HIGH : LOW);
  digitalWrite(PIN_RGB_G, estado_alarma ? LOW : HIGH);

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

// ======================= 8. MODO AUTONOMO (GIROS DE 90 GRADOS) ===========
/*
  La maqueta solo tiene esquinas de 90 grados y el ultrasonico va fijo
  al frente (sin servo), asi que el coche "voltea a ver" girando todo:
   1. Avanza recto.
   2. Si hay pared a menos de DIST_PARED cm: frena.
   3. Gira 90 grados a la DERECHA y mide. Si esta libre, sigue por ahi.
   4. Si no, gira 180 grados (queda mirando a la IZQUIERDA) y mide.
      Si esta libre, sigue por ahi.
   5. Si tambien esta cerrado (callejon), gira 90 grados mas a la
      izquierda y regresa por donde vino.

  El giro se hace por TIEMPO: el coche gira sobre su eje durante
  TIEMPO_GIRO_90 milisegundos. Ese tiempo depende de tus motores, pilas
  y piso, por eso hay que CALIBRARLO (ver la seccion 12 al final).
*/
int DIST_PARED     = 20;    // cm: a esta distancia frena (se cambia con umbral_dist en la app)
int DIST_LIBRE     = 25;    // cm: un lado se considera libre si mide mas que esto
int TIEMPO_GIRO_90 = 450;   // ms que tarda en girar 90 grados  <-- CALIBRAR
int VEL_GIRO       = 200;   // velocidad fija para girar (0-255), siempre la misma para que el giro sea igual
int VEL_AVANCE     = 170;   // velocidad para avanzar en modo autonomo

void frenar() {
  // pulso corto hacia atras para que no se siga de largo por la inercia
  if (movimientoActual == "ADELANTE") {
    analogWrite(PIN_EN, 255);
    motores(LOW, HIGH, LOW, HIGH);
    delay(60);
  }
  mover("STOP");
  delay(150);
}

void girar90(const String &lado, int veces) {
  analogWrite(PIN_EN, VEL_GIRO);
  if (lado == "IZQUIERDA") motores(LOW, HIGH, HIGH, LOW);
  else                     motores(HIGH, LOW, LOW, HIGH);
  movimientoActual = lado;
  delay(TIEMPO_GIRO_90 * veces);
  mover("STOP");
  delay(200);                    // deja que se asiente antes de medir otra vez
}

int medirSeguro() {
  int d1 = medirDistancia();
  delay(60);
  int d2 = medirDistancia();     // dos lecturas y se queda con la menor (mas segura)
  return min(d1, d2);
}

void modoAutonomo() {
  if (distancia_cm > DIST_PARED) {
    analogWrite(PIN_EN, VEL_AVANCE);
    motores(HIGH, LOW, HIGH, LOW);
    movimientoActual = "ADELANTE";
    return;
  }

  // --- Hay pared enfrente ---
  frenar();

  girar90("DERECHA", 1);                    // prueba a la derecha
  int der = medirSeguro();
  if (der > DIST_LIBRE) {
    Serial.printf("Pared! derecha libre (%d cm) -> sigue a la derecha\n", der);
  } else {
    girar90("IZQUIERDA", 2);                // media vuelta: queda mirando a la izquierda
    int izq = medirSeguro();
    if (izq > DIST_LIBRE) {
      Serial.printf("Pared! izquierda libre (%d cm) -> sigue a la izquierda\n", izq);
    } else {
      Serial.println("Callejon -> regresa por donde vino");
      girar90("IZQUIERDA", 1);              // queda mirando hacia atras
    }
  }

  distancia_cm = medirDistancia();          // medir de nuevo ya girado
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
  else if (c == "tiempo_giro") TIEMPO_GIRO_90 = r.intValue;
  DIST_PARED = umbral_dist;
}

void alRecibirControl(FirebaseStream data) {
  String ruta = data.dataPath();
  if (data.dataType() == "json") {
    FirebaseJson *json = data.to<FirebaseJson *>();
    const char *campos[] = {"comando", "modo", "velocidad", "umbral_gas", "umbral_dist", "umbral_luz", "tiempo_giro"};
    for (const char *c : campos) aplicarCampo(json, c);
  } else {
    if      (ruta == "/comando")     comando = data.to<String>();
    else if (ruta == "/modo")        modo = data.to<String>();
    else if (ruta == "/velocidad")   velocidad = constrain(data.to<int>(), 0, 255);
    else if (ruta == "/umbral_gas")  umbral_gas = data.to<int>();
    else if (ruta == "/umbral_dist") umbral_dist = data.to<int>();
    else if (ruta == "/umbral_luz")  umbral_luz = data.to<int>();
    else if (ruta == "/tiempo_giro") TIEMPO_GIRO_90 = data.to<int>();
    DIST_PARED = umbral_dist;
  }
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

// ======================= 9b. TAREA DE LA NUBE (NUCLEO 0) =================
// Mandar datos a Firebase tarda entre 0.2 y 1 segundo. Si se hace en el
// loop, durante ese tiempo el coche no mide distancia y se sigue derecho.
// Por eso se hace aqui, en el otro nucleo del ESP32, al mismo tiempo.
void tareaNube(void *param) {
  for (;;) {
    if (Firebase.ready()) {
      if (millis() - tNube > 1000) {
        tNube = millis();
        subirSensores();
      }
      if (millis() - tHistorial > 10000) {
        tHistorial = millis();
        subirHistorial();
      }
    }
    vTaskDelay(50 / portTICK_PERIOD_MS);
  }
}

// ======================= 10. SETUP =======================================
void setup() {
  Serial.begin(115200);

  pinMode(PIN_IN1, OUTPUT); pinMode(PIN_IN2, OUTPUT);
  pinMode(PIN_IN3, OUTPUT); pinMode(PIN_IN4, OUTPUT);
  pinMode(PIN_EN, OUTPUT);
  pinMode(PIN_TRIG, OUTPUT); pinMode(PIN_ECHO, INPUT);
  pinMode(PIN_BUZZER, OUTPUT);
  pinMode(PIN_RGB_R, OUTPUT); pinMode(PIN_RGB_G, OUTPUT);
  analogReadResolution(12);
  mover("STOP");

  dht.begin();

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
    Serial.println("Sin WiFi: modo local.");
  }

  configTime(-6 * 3600, 0, "pool.ntp.org", "time.nist.gov");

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

  // arranca la tarea de la nube en el nucleo 0
  xTaskCreatePinnedToCore(tareaNube, "nube", 10000, NULL, 1, NULL, 0);

  delay(1000);
}

// ======================= 11. LOOP ========================================
void loop() {
  if (WiFi.status() != WL_CONNECTED && movimientoActual != "STOP" && modo == "manual") {
    mover("STOP");
  }

  if (millis() - tDistancia > 60) {   // el HC-SR04 necesita ~60 ms entre lecturas
    tDistancia = millis();
    distancia_cm = medirDistancia();
    // freno inmediato si va hacia adelante y aparece algo enfrente
    int limite = (modo == "auto") ? DIST_PARED : umbral_dist / 2;
    if (movimientoActual == "ADELANTE" && distancia_cm <= limite) {
      mover("STOP");
    }
  }
  if (millis() - tSensores > 2000) {
    tSensores = millis();
    leerSensores();
  }
  estado_alarma = (nivel_gas >= umbral_gas) || (distancia_cm <= umbral_dist);

  revisarSerial();   // comandos de calibracion por el Monitor Serie

  if (modo == "auto") {
    modoAutonomo();
  } else {
    String cmd = comando;
    // freno de emergencia: no deja avanzar si la pared esta muy cerca
    if (cmd == "ADELANTE" && distancia_cm <= umbral_dist / 2) cmd = "STOP";
    if (cmd != movimientoActual) mover(cmd);
  }

  actualizarIndicadores();

  // La subida a Firebase ya NO va aqui: corre en otra tarea (tareaNube)
  // para que el loop nunca se quede esperando y el ultrasonico se lea a tiempo.

  if (verDistancia && millis() - tDebug > 200) {
    tDebug = millis();
    Serial.printf("Distancia: %d cm\n", distancia_cm);
  }
}
// ======================= 12. CALIBRACION DEL GIRO ========================
/*
  Abre el Monitor Serie a 115200 baudios (con "Nueva linea") y escribe:
    i  -> gira 90 grados a la izquierda
    d  -> gira 90 grados a la derecha
    v  -> da una vuelta completa (4 giros de 90)
    +  -> aumenta el tiempo de giro 20 ms
    -  -> disminuye el tiempo de giro 20 ms
    a  -> activa el modo autonomo
    s  -> STOP y modo manual
    u  -> muestra / oculta la distancia del ultrasonico cada 0.2 s

  Pon el coche en el piso DE LA MAQUETA con las pilas que vas a usar
  y prueba "d". Si gira menos de 90 grados usa "+", si gira de mas usa "-".
  Cuando quede exacto, copia el valor que sale en el Monitor Serie
  en TIEMPO_GIRO_90 (seccion 8) y vuelve a subir el codigo.
*/
void revisarSerial() {
  if (!Serial.available()) return;
  char c = Serial.read();
  if      (c == 'i') girar90("IZQUIERDA", 1);
  else if (c == 'd') girar90("DERECHA", 1);
  else if (c == 'v') { for (int k = 0; k < 4; k++) { girar90("DERECHA", 1); delay(500); } }
  else if (c == '+') TIEMPO_GIRO_90 += 20;
  else if (c == '-') TIEMPO_GIRO_90 -= 20;
  else if (c == 'a') { modo = "auto"; }
  else if (c == 's') { modo = "manual"; comando = "STOP"; mover("STOP"); }
  else if (c == 'u') { verDistancia = !verDistancia; return; }
  else return;
  Serial.printf("TIEMPO_GIRO_90 = %d ms   modo = %s\n", TIEMPO_GIRO_90, modo.c_str());
}
