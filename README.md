# ESP32 / Arduino · Proyectos IoT

Proyectos de Internet de las Cosas con **ESP32** y **Arduino IDE**: sensores, actuadores, control remoto y datos en tiempo real en la nube.

**Tecnologías:** C/C++ (Arduino) · ESP32 · Firebase Realtime Database · HTML/CSS/JavaScript · Chart.js · Sensores DHT11, HC-SR04, MQ-2, LDR

## 1. Rover IoT de inspección ambiental y seguridad

Proyecto de la materia *Tecnologías Emergentes* (Ing. Informática, ITSZ). Un carrito con ESP32 que mide el ambiente, detecta obstáculos y gas, y se maneja desde una **página web** a través de **Firebase**. Prototipo escolar.

![Panel web del rover](docs/img/app_web_dashboard.png)
<sub>Panel web con datos de demostración.</sub>

**Qué hace**

- Lee temperatura y humedad (DHT11), distancia (HC-SR04), gas/humo (MQ-2) y luz (fotorresistencia).
- Sube las lecturas a Firebase en vivo y guarda un historial cada 30 s.
- Se maneja desde la web: adelante, atrás, giros de 90° y STOP (también con las flechas del teclado).
- **Modo autónomo:** avanza solo y gira al detectar un obstáculo.
- Alarma con buzzer y LED RGB cuando hay gas o un obstáculo cerca; los umbrales se ajustan desde la web.
- Gráfica con las últimas 20 lecturas (Chart.js).

**Arquitectura**

![Arquitectura](docs/img/arquitectura.png)

**Conexiones**

| ESP32 | Módulo L298N |
|---|---|
| ![Conexiones al ESP32](docs/img/conexiones_esp32.png) | ![L298N](docs/img/conexion_l298n.png) |

![Divisores de voltaje](docs/img/divisores_voltaje.png)

**Archivos**

```
rover-iot-esp32/
├── Rover_IoT_ESP32/             Versión con driver L293D, servo SG90, faros y LCD 1602
├── Rover_IoT_ESP32_sin_servo/   Versión final con driver L298N y giros de 90°
└── app_web/index.html           Panel web (Firebase + Chart.js)
```

**Cómo usarlo**

1. En Arduino IDE instala la placa *ESP32* y las librerías *Firebase ESP Client* (Mobizt) y *DHT sensor library*.
2. En el `.ino` escribe tu red Wi-Fi (2.4 GHz), la URL de tu Realtime Database y el secreto de la base de datos.
3. En `app_web/index.html` pega la configuración de tu proyecto de Firebase.
4. Sube el código al ESP32 y abre la página web.

## 2. Lectura de temperatura y humedad (DHT11)

`dht11-lectura-serial/` — sketch básico que lee el DHT11 cada 2 segundos y muestra humedad y temperatura (°C y °F) en el monitor serie.

## Autor

**Héctor Ramiro Molina** · Ingeniería Informática, ITSZ · [github.com/Shon19](https://github.com/Shon19)
