# CHOMASE – Face Attendance System

## 1. Project Overview

CHOMASE is an AI-powered face attendance system developed on the ESP32-S3 platform. The system uses a camera module and an embedded face recognition pipeline to identify registered employees and automatically record their attendance.

The project combines embedded firmware, computer vision, face recognition, local data storage, time synchronization, and network communication into a standalone attendance terminal.

The main goal is to provide a compact, practical, and extensible attendance solution that can operate independently while supporting network-based data synchronization and remote monitoring.

## 2. Key Features

- Real-time face detection and recognition.
- Automatic attendance recording for registered employees.
- Employee enrollment and management.
- Face image quality assessment and alignment.
- Local storage of employee information, face data, and attendance records.
- Time synchronization through SNTP.
- Network connectivity and attendance data synchronization.
- Web-based dashboard for monitoring.
- Serial command interface for system configuration and management.
- Batch employee enrollment support.

## 3. Hardware Platform

The system is designed around the ESP32-S3-WROOM-N16R8 development platform.

### 3.1. Main Hardware

| Component | Description |
|---|---|
| Main MCU | ESP32-S3-WROOM-N16R8 |
| Flash | 16 MB |
| PSRAM | 8 MB Octal PSRAM |
| Camera | OV3660 |
| Camera Compatibility | OV2640 support enabled |
| Display | ST7789, 240 × 320 |
| Connectivity | Wi-Fi |
| Storage | SPIFFS |

### 3.2. Hardware Architecture

The ESP32-S3 handles camera acquisition, image processing, face recognition, attendance management, local storage, and network communication.

The camera provides image frames for the recognition pipeline, while the display presents system status and user interaction information.

## 4. System Architecture

The firmware is developed using the ESP-IDF framework and follows a component-based architecture. Each component is responsible for a specific function, allowing the system to be maintained and extended independently.

### 4.1. Firmware Components

| Component | Responsibility |
|---|---|
| `main` | Application entry point and system initialization |
| `common` | Shared definitions and common utilities |
| `camera` | Camera initialization and image acquisition |
| `display` | Display initialization and user interface rendering |
| `face_ai` | Face detection and recognition pipeline |
| `storage` | Persistent data storage |
| `rtc` | System time management |
| `employee` | Employee information management |
| `attendance` | Attendance processing and record management |
| `network` | Network connectivity and communication |
| `sync` | Data synchronization |

### 4.2. Task Distribution

The application distributes major processing workloads across the ESP32-S3's two CPU cores.

- **Core 0:** Camera acquisition and display-related operations.
- **Core 1:** AI processing and face recognition.

This arrangement helps separate image acquisition and user interface operations from computationally intensive recognition tasks.

## 5. AI Face Recognition

The face recognition subsystem is responsible for detecting faces, extracting facial features, and identifying registered employees.

The recognition pipeline includes:

1. Face detection.
2. Facial landmark detection.
3. Face image quality assessment.
4. Face alignment and preprocessing.
5. Feature extraction using a MobileFaceNet-based INT8 inference model.
6. Feature comparison against the enrolled face database.
7. Identity matching and result delivery to the firmware.

The embedded inference model uses the `face.espdl` model file.

The AI subsystem is integrated into the firmware through a dedicated component interface, separating AI processing from the attendance management logic.

## 6. Attendance Management

The attendance component processes recognition results and manages employee attendance records.

Its main responsibilities include:

- Receiving employee identification results.
- Managing attendance events.
- Recording attendance timestamps.
- Maintaining employee attendance history.
- Supporting attendance data retrieval and synchronization.

Attendance records are stored locally so that the system can continue operating without a permanent network connection.

## 7. Data Storage

The system uses SPIFFS as its local persistent storage solution.

The main data files include:

| File | Description |
|---|---|
| `/spiffs/employees.bin` | Employee information |
| `/spiffs/attendance.bin` | Attendance records |
| `/spiffs/face_db.bin` | Registered facial feature database |

PSRAM is also used for runtime data and caching to reduce unnecessary access to persistent storage.

## 8. Time Management

The RTC component provides system time management for attendance events.

The system supports network-based time synchronization using SNTP servers:

- `pool.ntp.org`
- `time.google.com`

The local time zone is configured for UTC+7.

Accurate timestamps are important for attendance records, event management, and synchronization between the terminal and external services.

## 9. Network Communication

The network component manages Wi-Fi connectivity and provides communication capabilities for the attendance terminal.

The system supports:

- Network configuration.
- Wi-Fi connectivity.
- HTTP-based communication.
- Web dashboard access.
- Attendance data synchronization.
- Optional webhook integration.

The web dashboard operates on port `80`.

## 10. User Interface

The display component uses an ST7789 TFT display with a resolution of 240 × 320 pixels.

It provides visual feedback about the operating state of the attendance terminal, including:

- System initialization.
- Camera status.
- Face recognition status.
- Attendance operation status.
- Date and time information.
- Network and synchronization status.

The interface is designed to make the system's operating state easy to monitor.

## 11. Serial Command Interface

The firmware provides a serial command interface for system configuration, employee management, and debugging.

Available commands include:

| Command | Function |
|---|---|
| `scan` | Scan or inspect the current system state |
| `wifi` | Configure or inspect Wi-Fi settings |
| `wifi ap` | Manage access point configuration |
| `enroll` | Start employee enrollment |
| `logs` | Display system logs |
| `server` | Manage server-related settings |
| `sync` | Trigger data synchronization |
| `list` | List registered employees |
| `delete` | Delete an employee |
| `clear` | Clear stored data |
| `profile` | Display system profile information |
| `mem` | Display memory information |

## 12. Batch Enrollment Tool

The project includes a Python utility for batch employee enrollment.

Location:

`firmware/tools/batch_upload.py`

This tool helps automate the process of submitting employee enrollment data to the attendance system, reducing the need to enroll employees individually through the terminal.

## 13. Repository Structure

The repository is organized to separate firmware implementation, AI-related resources, and supporting tools.

```text
Chomase-Face-Attendance-System/
│
├── firmware/
│   ├── main/
│   ├── components/
│   │   ├── common/
│   │   ├── camera/
│   │   ├── display/
│   │   ├── face_ai/
│   │   ├── storage/
│   │   ├── rtc/
│   │   ├── employee/
│   │   ├── attendance/
│   │   ├── network/
│   │   └── sync/
│   │
│   ├── tools/
│   │   └── batch_upload.py
│   │
│   ├── partitions.csv
│   └── sdkconfig.defaults
│
├── model AI/
│
└── README.md
```

## 14. Getting Started

### 14.1. Requirements

- ESP32-S3-WROOM-N16R8 development board.
- Compatible camera module.
- ST7789 display.
- ESP-IDF development environment.
- Python environment for supporting tools.

### 14.2. Build and Flash

Navigate to the firmware directory:

```bash
cd firmware
```

Configure the project:

```bash
idf.py menuconfig
```

Build the firmware:

```bash
idf.py build
```

Flash the firmware and open the serial monitor:

```bash
idf.py -p PORT flash monitor
```

Replace `PORT` with the serial port connected to the ESP32-S3.

## 15. Project Team

| Member | Responsibility |
|---|---|
| **Lê Trần Nguyên (黎陳原)** | Firmware Design and Development |
| **Võ Đăng Khoa (武登科)** | AI Model Training |
| **Trần Khắc Tâm (陳刻心)** | Model Integration into Firmware and Hardware Circuit Design |

## 16. Research and Usage

CHOMASE is developed as an embedded AI and face recognition attendance system for learning, experimentation, and research.

The project is made available for educational and research purposes. Students, researchers, developers, and other interested individuals are welcome to study, explore, modify, and reuse the implementation in their own research and learning activities.

When using or referencing this project in academic work, technical reports, or other research publications, attribution to the original project and its contributors is appreciated.

This project is intended to serve as a practical reference for embedded AI development, edge face recognition, ESP32-S3 applications, and automated attendance systems.

---

**CHOMASE – Embedded AI Face Attendance System**