# T3 Code for the Cardputer ADV

A native [T3 Code](https://github.com/pingdotgg/t3code) client for the M5Stack Cardputer ADV
(ESP32-S3, 8 MB flash, no PSRAM). It lists threads, follows them live, sends messages, starts new
threads, and answers permission requests and questions. Written against T3 Code 0.1.17.

## Keys

| Where | Key | Does |
| --- | --- | --- |
| Everywhere | Fn + `;` `.` | up, down |
| | Fn + `,` `/` | page up, page down |
| | Fn + `` ` `` | back |
| | Alt or Opt + letter | Polish letter (`x` gives `ź`) |
| Thread list | Enter, `n`, `s` | open, new thread, settle |
| | Tab or `m` | menu: sound, Wi-Fi, pairing, sign out |
| Thread | type, Enter | send; while the agent works this steers it |
| | number | answer a permission request or a question |
| | Ctrl+C | stop the agent |
| | Ctrl+T | show long tool rows in full |
| New thread | Tab, Fn+Tab | model, access mode |

The screen dims after 1 minute and goes dark after 3, except during setup. Any key wakes it.

## Pairing

On the server run `t3 pair`, then type the server address and the code on the Cardputer. The device
asks only for permission to read and operate threads. Its session ends after 30 days without use;
it can also be revoked on the server with `t3 auth session`.

The Wi-Fi password, the access token and the device key are stored unencrypted in the flash. If the
device is lost, revoke its session.

## Build and install

    nix shell nixpkgs#platformio -c pio run          # .pio/build/release/firmware.bin
    test/run.sh                                      # host tests, needs g++

`tools/flash.py firmware.bin` installs through a running Launcher 3.x and keeps Launcher. The binary
must fit the app slot. `partitions.csv` is only for a device without a launcher.

The `debug` build adds a serial console that `tools/console.py` drives: press keys, take
screenshots, read memory use, drop Wi-Fi, force a token renewal. It can read and answer threads over
USB, so do not leave it installed.

## Protocol

- `/ws?orchestrationProtocol=2` carries Effect RPC as JSON text frames. Every `Chunk` is answered
  with an `Ack`.
- `orchestration.subscribeShell` feeds the thread list. Only its first snapshot is complete; later
  ones refresh project details and carry no threads.
- `orchestration.subscribeThread` feeds the open thread. A text delta names its offset in UTF-16
  units; one that does not fit makes the client subscribe again.
- Sign-in is a token exchange at `/oauth/token` bound to a P-256 key made on the device (DPoP).
  Tokens last an hour and are renewed with the same key, also after they expire.

Snapshots run to hundreds of kilobytes, so JSON is parsed as it arrives and never held whole. The
client keeps the newest 40 KB of text of the open thread, at most 8 KB per message.

## License

GPL-3.0-or-later, see [LICENSE](LICENSE). The font in `src/font_6x12.h` is in the public domain.
