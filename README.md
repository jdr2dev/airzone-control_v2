# Control de temperatura con TFT, tactil, endpoints HTTP y meteo exterior

Este proyecto controla un sistema de climatizacion desde un ESP32 con pantalla TFT tactil. Lee temperatura y humedad interior con un DHT11, muestra informacion en pantalla, envia comandos HTTP de encendido/apagado, ofrece una API web local y consulta la prevision exterior usando Open-Meteo.

## Hardware usado

- ESP32.
- Pantalla TFT compatible con `TFT_eSPI`.
- Panel tactil XPT2046.
- Sensor DHT11.
- Conexion WiFi.

## Pinout principal

| Funcion | Pin |
| --- | --- |
| Retroiluminacion TFT | GPIO 21 |
| Touch CS | GPIO 33 |
| Touch IRQ | GPIO 36 |
| Touch SCLK | GPIO 25 |
| Touch MISO | GPIO 39 |
| Touch MOSI | GPIO 32 |
| DHT11 | GPIO 27 |

## Pantallas

### Sistema apagado

La pantalla principal en modo OFF muestra:

- Estado del sistema.
- Temperatura interior grande.
- Humedad interior.
- Temperatura exterior.
- Prevision del dia.
- Estado WiFi e IP local.
- Boton grande para encender.
- Pulsacion larga en el boton rojo para apagar todos los equipos.

### Sistema encendido

La pantalla ON muestra cuatro tarjetas:

- Temperatura interior.
- Humedad interior.
- Temperatura minima objetivo.
- Temperatura exterior.

Tambien muestra una banda compacta de prevision y los botones:

- `OFF`: apaga el sistema.
- Pulsacion larga en el boton rojo: apaga todos los equipos con `/apagar`.
- `-`: baja la temperatura minima objetivo.
- `+`: sube la temperatura minima objetivo.
- `TIMER`: cambia el temporizador en pasos de 15 minutos. Cuando esta activo, el boton muestra los minutos restantes.

## Logica de temperatura

El sistema compara la temperatura interior con la temperatura minima configurada:

- Si el sistema esta encendido y la temperatura interior baja hasta `minTemp`, se llama al endpoint de apagado.
- Se usa una histeresis de `0.5 C` para evitar encendidos/apagados repetidos cerca del limite.
- La temperatura minima se puede ajustar entre `5.0 C` y `35.0 C`.

## Temporizador

El temporizador permite apagar automaticamente el sistema.

- Cada toque en `TIMER` suma 15 minutos.
- El maximo es 120 minutos.
- Al pasar de 120 vuelve a 0.
- Cuando el tiempo termina, se llama al endpoint de apagado y se limpia el temporizador.

## Control remoto HTTP

El encendido y apagado se hacen llamando a un equipo remoto por HTTP:

- Encendido: `http://192.168.150.230/abrir?id=1`
- Apagado: `http://192.168.150.230/cerrar?id=1`
- Apagado total: `http://192.168.150.230/apagar`
- Estado general: `http://192.168.150.230/estado`

El identificador se configura en el sketch con `CONTROL_ID`, que por defecto vale `1`. La direccion base se configura con `CONTROL_BASE_URL`.
La pantalla muestra `ID 1` en la cabecera y cuatro puntos numerados con el estado de las rejillas. Verde indica `true`, rojo indica `false` y gris indica que todavia no se ha leido el estado.

## WiFi y API local

El ESP32 se conecta a la red WiFi configurada en el sketch y arranca un servidor HTTP en el puerto 80.

Endpoints disponibles:

| Metodo | Ruta | Funcion |
| --- | --- | --- |
| GET | `/status` | Devuelve estado completo en JSON |
| GET | `/control/estado` | Lee `/estado` y devuelve el estado de las rejillas |
| GET | `/estado` | Alias local de `/control/estado` |
| POST | `/power/on` | Llama a `/abrir?id=CONTROL_ID` |
| POST | `/power/off` | Llama a `/cerrar?id=CONTROL_ID` |
| POST | `/power/all/off` | Llama a `/apagar` para apagar todo |
| GET/POST | `/apagar` | Alias local para apagar todo |
| POST | `/temp/min?value=18.5` | Cambia temperatura minima |
| POST | `/timer?min=60` | Configura temporizador |
| POST | `/message?text=Hola&seconds=3` | Muestra mensaje temporal |
| GET | `/backlight?value=10` | Prueba brillo de pantalla |

Ejemplo de respuesta de `/status`:

```json
{
  "power": true,
  "controlId": 1,
  "remoteValid": true,
  "remoteAireEncendido": true,
  "remoteRejillas": [true, false, false, false],
  "temp": 22.4,
  "hum": 45,
  "minTemp": 18.0,
  "timerRemaining": 45,
  "weatherValid": true,
  "outdoorTemp": 17.8,
  "forecastMin": 12.0,
  "forecastMax": 24.0,
  "precipProb": 20,
  "weatherCode": 1
}
```

## Meteo exterior

La prevision se obtiene desde Open-Meteo, sin API key.

Actualmente esta configurada para Murcia:

```cpp
const float WEATHER_LAT = 37.9922f;
const float WEATHER_LON = -1.1307f;
const char* WEATHER_TZ = "Europe%2FMadrid";
```

El ESP32 consulta:

- Temperatura exterior actual.
- Codigo meteorologico.
- Temperatura minima del dia.
- Temperatura maxima del dia.
- Probabilidad maxima de precipitacion.

La consulta se repite cada 30 minutos.

## Brillo de pantalla

La retroiluminacion se controla por PWM en `TFT_BL`.

Valores configurables:

```cpp
#define BACKLIGHT_BRIGHTNESS_ON 255
#define BACKLIGHT_BRIGHTNESS_DIM 10
#define BACKLIGHT_DIM_TIMEOUT 10000UL
#define BACKLIGHT_ACTIVE_LOW false
```

Funcionamiento:

- Al iniciar, la pantalla se pone al brillo maximo.
- Tras el tiempo configurado sin tocar la pantalla, baja al brillo atenuado.
- Si la pantalla esta atenuada, el primer toque solo despierta la pantalla.
- El siguiente toque ya pulsa botones normalmente.

Si el brillo no cambia con `/backlight?value=0`, probablemente el pin de retroiluminacion no esta controlado por `GPIO 21` o esta conectado directamente a alimentacion.

## Estructura del codigo

El sketch esta organizado en bloques:

- Configuracion WiFi y pines.
- Control remoto HTTP.
- Objetos globales.
- Control de retroiluminacion.
- Estado del sistema.
- Lectura de meteo exterior.
- API HTTP.
- Lectura del sensor DHT.
- Logica de temperatura y temporizador.
- Gestion tactil.
- Dibujo de interfaz.
- `setup()` y `loop()`.

## Notas importantes

- Las credenciales WiFi estan escritas directamente en el sketch. Si se comparte el proyecto, conviene moverlas a un archivo separado no publicado.
- La API local no tiene autenticacion. Cualquier dispositivo en la misma red podria llamar a los endpoints.
- El proyecto depende de la configuracion correcta de `TFT_eSPI` para el modelo exacto de pantalla.
- La lectura tactil usa calibracion fija con `map()`. Si el tactil no coincide con los botones, hay que ajustar los valores minimos y maximos.
