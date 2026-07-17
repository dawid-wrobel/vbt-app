# VBT Tracker

**A full-stack IoT system for real-time velocity-based strength training feedback — built from bare-metal firmware on an ESP32-C6 to a production iOS app running in the cloud.**

I built this as my engineering project because I wanted to replace the guesswork in fatigue management during weightlifting with actual data. Commercial VBT devices cost hundreds of dollars and lock you into proprietary apps.

---

## What It Does

The device measures acceleration and rotation 50 times per second during a set. Onboard firmware detects each repetition, computes concentric and eccentric phase durations, integrates velocity, and streams the result to your iPhone in real time over WebSocket. After finishing a set you see a per-rep velocity chart, phase timings, and session history.

---

## Screenshots

| Select Exercise | Session Screen | Live Reps |
|:-:|:-:|:-:|
| ![Select Exercise](assets/screen_train.PNG) | ![Session](assets/screen_session.PNG) | ![Live](assets/screen_live.PNG) |

| Session Details | History | Session Detail Chart |
|:-:|:-:|:-:|
| ![Details](assets/screen_details.PNG) | ![History](assets/screen_history.PNG) | ![Chart](assets/screen_chart.PNG) |

## Device

![IoT Device](assets/device.jpeg)

*Seeed XIAO ESP32-C6 + DFRobot SEN0250 BMI160 IMU + 3.7V LiPo*

---

## Architecture

```
BMI160 Sensor ──I2C──► ESP32-C6 Firmware
                              │
                         WSS (port 443)
                              │
                     ┌────────▼─────────┐
                     │  Node.js Server  │
                     │  Railway Cloud   │
                     │                  │
                     │  WebSocket relay │◄──── iPhone App
                     │  REST API        │────► iPhone App
                     │  JWT auth        │
                     └────────┬─────────┘
                              │
                        MongoDB Atlas
                        (session docs)
```

The server plays two roles simultaneously: a **WebSocket relay broker** that streams rep data from the sensor to the app in real time, and a **REST API** that handles persistent operations like creating sessions, saving reps, and fetching history. Both share a single TCP port — required by Railway's single-port-per-service constraint — using Node's `http.createServer` with `noServer: true` WebSocket upgrade handling.

iOS blocks direct peer-to-peer WebSocket connections from external devices, so the cloud server acts as the intermediary. Both the ESP32 and the iPhone connect to the same Railway endpoint and messages are relayed between them.

---

## Key Features

- **Orientation-independent rep detection** — uses gyroscope magnitude `‖G‖ = √(gx² + gy² + gz²)` so the sensor works regardless of how it's mounted on the barbell
- **Auto-calibration on boot** — 200 static samples eliminate sensor bias before a session starts
- **Trapezoidal velocity integration** with exponential drift correction (α = 0.94), tuned empirically from 18 reps of logged data
- **Live parameter tuning via WebSocket** — detection thresholds update on the sensor without reflashing firmware
- **State machine rep detection** with configurable debounce, minimum phase duration, and static confirmation window
- **Sub-200ms end-to-end latency** from movement to screen update
- **Session history** with per-rep metrics, velocity-per-rep chart, and CSV/JSON export
- **Standalone iOS build** — Release build via Xcode embeds the JS bundle
- **Auto-deploy CI/CD** — every `git push` to `main` triggers Railway rebuild

---

## Tech Stack

| Layer | Technologies |
|-------|-------------|
| **Firmware** | C++, Arduino IDE, DFRobot_BMI160, WebSocketsClient, ArduinoJson |
| **Hardware** | Seeed XIAO ESP32-C6, DFRobot SEN0250 (BMI160), 3.7V LiPo |
| **Backend** | Node.js 22, Express.js, ws (WebSocket), Mongoose, JWT, bcrypt |
| **Mobile** | React Native, Expo SDK 56, React Navigation, Axios, react-native-chart-kit |
| **Database** | MongoDB Atlas (M0 free tier) |
| **Infra** | Railway (auto-deploy from GitHub), HTTPS/WSS SSL termination |
| **Protocols** | I2C (ESP32↔IMU), WiFi 802.11n, WSS (real-time), HTTPS REST (persist) |

---

## Screens

| Screen | Component | Purpose |
|--------|-----------|---------|
| Select Exercise | `HomeScreen.js` | Exercise list from database, navigate to session |
| Session | `SessionScreen.js` | Today's history, live rep counter and velocity |
| Session Details | `SessionDetailScreen.js` | Velocity chart, per-rep stats, CSV/JSON export |
| Sensor Test | `SensorTestScreen.js` | Live diagnostics: accel, gyro, velocity, temporary rep count (not saved) |
| History | `HistoryScreen.js` | All sessions with summary stats |

---

## Rep Detection Parameters

Thresholds were tuned from 18 logged repetitions. These can also be updated live from the app via WebSocket without reflashing:

| Parameter | Default | Reasoning |
|-----------|---------|-----------|
| `gyroMotion` | 55 °/s | Resting noise is 0–15 °/s; real movement spikes above 60 °/s |
| `gyroStatic` | 18 °/s | Safe margin above resting noise floor |
| `accelMotion` | 16 m/s² | Eccentric return regularly hits 13–15 m/s² — threshold above that |
| `minConc` | 250 ms | Filters false positives shorter than a real lift |
| `debounce` | 800 ms | Prevents double-counting during eccentric return |
| `staticConfirm` | 250 ms | Sensor must be still this long to confirm rep end |

---

## Velocity Calculation

```
Dynamic acceleration:
  a_dyn(t) = ‖A(t)‖ - ‖A_cal‖

Trapezoidal integration with drift correction:
  v(t) = v(t-1) × 0.94 + [a_dyn(t) + a_dyn(t-1)] / 2 × Δt

  Δt = 0.02s (50 Hz)
  ‖A_cal‖ = gravity magnitude from 200-sample static calibration
```

---

## Getting Started

### Prerequisites

- Node.js ≥ 18, npm ≥ 9
- Expo CLI — `npm install -g expo-cli`
- Arduino IDE ≥ 2 with ESP32 board package installed
- MongoDB Atlas account (free M0 cluster)
- Railway account (free tier)
- macOS + Xcode for iOS device builds

### 1. Backend

```bash
git clone https://github.com/dawid-wrobel/vbt-backend.git
cd vbt-backend
npm install
cp .env.example .env
```

`.env`:
```env
MONGO_URI=mongodb+srv://<user>:<pass>@<cluster>.mongodb.net/vbt?retryWrites=true&w=majority
JWT_SECRET=your_random_secret_min_32_chars
PORT=3000
```

```bash
npm run dev
curl http://localhost:3000/health               # → {"status":"ok"}
curl http://localhost:3000/api/exercises/seed   # seed default exercises
```

### 2. Mobile App

```bash
git clone https://github.com/dawid-wrobel/vbt-tracker.git
cd vbt-tracker
npm install
```

Create `.env` in the project root:

```env
API_URL=https://your-app.up.railway.app/api
API_TOKEN=eyJhbGc...
```

Get your token by registering once:

```bash
curl -X POST https://your-app.up.railway.app/api/auth/register \
  -H "Content-Type: application/json" \
  -d '{"name":"Your Name","email":"you@email.com","password":"yourpassword"}'
```

`API_URL` and `API_TOKEN` are loaded automatically via `expo-constants` — no hardcoded values in source code.

```bash
npx expo install expo-constants
npx expo run:ios --device
# or open ios/tracker.xcworkspace in Xcode → Product → Run (Release) for standalone build
```

### 3. Firmware

**Wiring:**

| SEN0250 | XIAO ESP32-C6 |
|---------|---------------|
| VCC (RED) | 3V3 |
| GND (BLACK) | GND |
| SDA (GREEN) | D4 (SDA) |
| SCL (BLUE)  | D5 (SCL) |
| LiPo + | BAT+ pad (PCB back) |
| LiPo - | BAT- pad (PCB back) |

Install libraries in Arduino IDE: `DFRobot_BMI160`, `WebSockets` (Markus Sattler), `ArduinoJson`. Select board `XIAO_ESP32C6`.

Configure in sketch:
```cpp
const char* WIFI_SSID = "<WIFI_SSID>";
const char* WIFI_PASS = "<WIFI_PASSWORD>";
const char* WS_HOST = "<my production link>.up.railway.app"; 
const int   WS_PORT   = 443;
```

Upload. Hold **BOOT** + tap **RESET** if the device doesn't enter bootloader automatically.

---

## Database Schema

Sessions are stored as MongoDB documents with embedded rep arrays:

```js
{
  _id: ObjectId,
  userId: ObjectId,
  exerciseName: "Overhead Press",
  startTime: Date,
  endTime: Date,
  reps: [
    {
      repNumber: 1,
      concentricDuration: 646,   // ms
      eccentricDuration: 949,    // ms
      peakVelocity: 1.09,        // m/s
      avgVelocity: 0.66,         // m/s
    }
    // ...
  ],
  summary: {
    totalReps: 10,
    avgVelocity: 0.95,
    peakVelocity: 2.32,
    avgConcentricDuration: 892
  }
}
```

---

## API

All protected endpoints require `Authorization: Bearer <token>`.

| Method | Endpoint | Auth | Description |
|--------|----------|------|-------------|
| POST | `/api/auth/register` | — | Create user, returns JWT |
| POST | `/api/auth/login` | — | Login, returns JWT |
| GET | `/api/exercises` | ✓ | List exercises |
| POST | `/api/sessions/start` | ✓ | Create session |
| POST | `/api/sessions/rep` | ✓ | Append rep |
| PUT | `/api/sessions/:id/finish` | ✓ | Close session, compute summary |
| GET | `/api/sessions` | ✓ | Session history |
| GET | `/api/sessions/:id` | ✓ | Full session with reps |
| GET | `/api/sessions/:id/export?format=csv` | ✓ | Export CSV or JSON |

---

## License

MIT

---

*Built by [Dawid Wróbel](https://github.com/dawid-wrobel) — engineering project, 2026*
