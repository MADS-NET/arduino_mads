# nesso-wifi

Provisions WiFi credentials onto an Arduino Nesso N1 over Bluetooth LE.
Put the Nesso in setup mode (it shows the BLE screen), then:

    cmake -Bbuild -GNinja && cmake --build build
    ./build/nesso-wifi                      # interactive: scan, pick, enter password
    ./build/nesso-wifi --ssid Home --password secret
    ./build/nesso-wifi --list               # just list nearby Nesso devices
    ./build/nesso-wifi --saved              # show the networks saved on the Nesso
    ./build/nesso-wifi --forget Home --forget Office
    ./build/nesso-wifi --forget-all
    ./build/nesso-wifi --ssid Home --password secret --set address=10.0.0.5
    ./build/nesso-wifi --edit Home --set port=9093
    ./build/nesso-wifi --set name=lab-imu   # a device-wide setting

The Nesso keeps up to 20 saved networks. `--forget` (repeatable),
`--forget-all` and `--saved` can be combined (run in that order, then exit) but
not with `--ssid`. In the interactive menu, `[s]aved` opens a screen to view
the list (most recent first) and forget one network by number, or `[a]ll`.

## Per-network settings

The sketch running on the Nesso may declare settings (string key/value pairs
such as a server `address` and `port`) that are stored with each saved
network. The tool reads the declared keys, labels and defaults from the
device; nothing is hard-coded, and with no declared settings nothing changes.

- Interactive: after the password, each setting is prompted as
  `<label> [<current>]:` (Enter keeps the current value). The device marks each
  setting as required or optional; a required setting must be given, while an
  optional one may be left empty.
- `--set KEY=VALUE` (repeatable) with `--ssid` provides settings when joining.
  Every required setting must be given or already stored for that SSID, else
  the tool exits with an error before sending anything.
- `--edit SSID --set KEY=VALUE ...` changes the settings of a saved network
  without joining it; an empty value resets the key to its default (not
  allowed for required settings). Not combinable with `--ssid`, `--forget`,
  `--forget-all`.
- `--saved` and the `[s]aved` screen show each network's effective settings,
  marking defaults with `(default)`. In the screen, `e<number>` edits a
  network: Enter keeps a value, `-` resets it to the default.

## Device-wide settings

The sketch may also declare settings that belong to the board rather than to a
network, such as the MADS agent name (`name`) of the `nesso_n1_agent` sketch.
They are never required, and an empty value resets them to their default.

- `--set KEY=VALUE` for such a key needs no `--ssid` or `--edit`; alone, the
  tool applies it and exits. With `--ssid`, `--edit`, `--saved` or `--forget`
  it is applied first, then the rest runs.
- `--saved` and the `[s]aved` screen show them on a `Device` line above the
  networks; in the screen, `d` edits them.

On macOS the terminal app needs Bluetooth permission (System Settings >
Privacy & Security > Bluetooth).

Exit codes: 0 success, 1 failure, 2 no device found.

Licensing note: SimpleBLE is BUSL-1.1 (free for non-commercial use only).
