# Bid Ask Streamer

A small C++20 command-line program that connects to the **Upstox Market Data Feed V3** WebSocket, subscribes to a list of instruments (for example the Nifty 50 stocks) in `full` mode, and prints one line per tick with the last traded price and the best bid/ask.

It is a C++ port of a Node.js script that used the `upstox-js-sdk`. Because the SDK is not used here, this program does the SDK's work itself.

## What it does

1. **Authorizes.** It calls `GET https://api.upstox.com/v3/feed/market-data-feed/authorize` with your access token and gets back a single-use `wss://` URL.
2. **Connects** to that URL over TLS (Boost.Beast).
3. **Subscribes** by sending a binary JSON frame with `mode: "full"` and your instrument keys.
4. **Decodes** each incoming message. The feed is Protocol Buffers, not JSON.
5. **Prints** one row per instrument for every tick.
6. **Reconnects automatically** if the connection drops: every 5 seconds, up to 20 attempts in a row. The counter resets after a successful connection, and a new authorized URL is fetched on each attempt.
7. **Shuts down** cleanly on Ctrl+C.

### Output format

Each line has 8 right-aligned columns, each 20 characters wide:

| Column | Meaning |
|--------|---------|
| 1 | Instrument key (e.g. `NSE_EQ\|INE002A01018`) |
| 2 | Last trade time (epoch milliseconds) |
| 3 | Last traded quantity |
| 4 | Last traded price |
| 5 | Best bid quantity |
| 6 | Best bid price |
| 7 | Best ask quantity |
| 8 | Best ask price |

Index instruments and market-info messages are ignored, as in the original script.

## Project layout

| File | Purpose |
|------|---------|
| [main.cpp](/main.cpp) | The whole program: authorize, connect, subscribe, decode, print, reconnect |
| [MarketDataFeedV3.proto](/MarketDataFeedV3.proto) | Trimmed protobuf schema for the feed (only the fields this program reads) |
| [win_certs.cpp](/win_certs.cpp) / [win_certs.hpp](/win_certs.hpp) | Windows only: loads the Windows certificate store into OpenSSL |
| [CMakeLists.txt](/CMakeLists.txt) | Build configuration |
| [vcpkg.json](/vcpkg.json) | Dependency list for vcpkg (Windows/MSVC builds) |
| [nifty50-keys.json](/nifty50-keys.json) | Instrument keys to subscribe to (JSON array of strings) |
| [.env]() | Template for your access token |

## Configuration

### Access token

Put in your token in `.env`:

```
ACCESS_TOKEN=your_access_token_here
```

You can also set `ACCESS_TOKEN` as a normal environment variable. A variable that is already set takes priority over `.env`. Upstox access tokens expire daily, so you must generate a fresh one each trading day.

### Instruments

`nifty50-keys.json` is a JSON array of Upstox instrument keys. The file in this repo is only a two-entry placeholder. Replace it with your full list. If you have the original `nifty50-keys.js` module (exporting an array), convert it with:

```sh
node -e "console.log(JSON.stringify(require('./nifty50-keys'),null,2))" > nifty50-keys.json
```

### Where files are read from

`.env` and `nifty50-keys.json` are read from the **current working directory**, so run the program from a folder that contains them (or copy them next to the executable).

## Requirements

- A C++20 compiler (MSVC 2022, GCC 11+, or Clang 14+)
- CMake 3.16+
- Boost 1.74+ (Asio and Beast, header-only)
- OpenSSL
- Protocol Buffers (library and `protoc`)
- nlohmann/json

## Build

### Windows — Visual Studio + vcpkg

Requires Visual Studio 2022 (or Build Tools) with the **Desktop development with C++** workload, CMake, and [vcpkg](https://github.com/microsoft/vcpkg).

```sh
cmake -S . -B build -G "Visual Studio 17 2022" -A x64  -DCMAKE_TOOLCHAIN_FILE="C:/vcpkg/scripts/buildsystems/vcpkg.cmake"  -DVCPKG_TARGET_TRIPLET=x64-windows-static-md
cmake --build build --config Release
```

Change the vcpkg path to wherever you installed it. The first configure takes a while, because vcpkg builds Boost, OpenSSL and protobuf from source. vcpkg reads `vcpkg.json` and installs the dependencies automatically.

The executable is `build\Release\streamer.exe`.

## Run

Put `.env` and [`nifty50-keys.json`](nifty50-keys.json) in the folder you run from.

Windows (Visual Studio build):

```sh
cd build\Release
copy ..\..\nifty50-keys.json .
copy ..\..\.env .
streamer.exe
```

Ticks appear while the market is open. Outside market hours the connection stays open but few or no ticks arrive. Press **Ctrl+C** to stop.

## Troubleshooting

| Problem | Likely cause and fix |
|---------|----------------------|
| `No broker access token` | `ACCESS_TOKEN` is not set, or `.env` is not in the current folder. |
| `Authorize failed: HTTP 401` | Token is expired or invalid. Generate a new one. |
| `Cannot open nifty50-keys.json` | Run from a folder that contains the file. |
| `Host not found` | No internet, or DNS/proxy problem. |
| Certificate verify failed (Windows) | The Windows cert store could not be loaded, or a proxy or antivirus is intercepting HTTPS. |
| `Unable to find a valid Visual Studio instance` | Install the *Desktop development with C++* workload, delete `build`, and reconfigure. |
| vcpkg download errors (`curl error 35`) | Network, VPN, proxy or antivirus is blocking GitHub. Try `curl --ssl-no-revoke -I https://github.com`, disable HTTPS scanning, or use the MSYS2 build. |
| `Could not make proto path relative ... MarketDataFeedV3.proto: No such file` | The `.proto` file is missing from the project folder or has a hidden `.txt` extension. |
| All values are zero, or `invalid protobuf payload` | The trimmed `.proto` does not match Upstox's current schema. Compare field numbers with Upstox's official `MarketDataFeedV3.proto`. |

If a build leaves a stale cache (for example after switching generators), delete the `build` folder and configure again.

## Notes and limitations

- `MarketDataFeedV3.proto` is a trimmed version that declares only the fields this program uses. Protobuf skips unknown fields, so this is safe, but the **field numbers must match Upstox's official schema**. If Upstox changes the schema, update this file.
- If a feed has no bid/ask depth, the bid/ask columns print as `0` and the program continues. The original Node script would have dropped the rest of that message.
- Ctrl+C stops the program without sending a WebSocket close frame.
- Only `NSE_EQ`-style equity feeds with full market data are printed. Index feeds are skipped.
- This program only reads market data. It does not place orders.

## Contributors
1. Praful Pathare - Primary Contact