"use strict";

let streamEnabled = true;
let panelBusy = false;
let startedRadarHere = false;
let recording = false;
let captured = [];
const maxSamples = 12000;
const wifiResults = new Map();
let scanNumber = 0;
const gestureScores = new Map();
let gestureCount = 0;
let bleDevice = null;
let alertLevel = null;
let integratedBle = false;
let integratedWifi = false;
let boardIdentified = false;
let wifiScanning = false;
const alertService = 0x1802;
const alertCharacteristic = 0x2a06;

function syncPanelControls() {
  const mode = $("mode").value;
  document.body.dataset.mode = mode;
  $("profileTitle").textContent = $("mode").selectedOptions[0].textContent;
  $("firmwareImage").disabled = $("refresh").disabled = $("firmwareOpen").disabled = $("board").disabled = firmwareBusy || Boolean(port) || $("connect").disabled;
  $("consoleBaud").disabled = Boolean(port);
  $("connect").hidden = mode === "camera" && !port;
  document.querySelectorAll("[data-profile]").forEach(el => { el.hidden = el.dataset.profile !== mode; });
  if (mode === "shell" && integratedBle) $("bleWorkbench").hidden = false;
  $("bleStart").hidden = mode !== "shell" || !integratedBle;
  const unavailable = awaitingFirmware || !port || panelBusy || switching || $("connect").disabled;
  document.querySelectorAll("[data-shell-action]").forEach(el => { el.disabled = unavailable; });
  const wifiBlock = !port ? "Connect the board over J1 to enable Wi-Fi scanning."
    : awaitingFirmware || !boardIdentified ? "Waiting for Workbench to report its firmware."
    : !integratedWifi ? "Wi-Fi scanning requires Workbench 0.6.1-dev or 0.6.2-dev."
    : wifiScanning ? "Scan in progress. The results appear below."
    : unavailable ? "The board is busy. Scanning will be available when the current action finishes."
    : "";
  $("shellWifiScan").disabled = Boolean(wifiBlock);
  $("shellWifiHelp").textContent = wifiBlock;
  $("shellWifiHelp").hidden = !wifiBlock;
  $("send").disabled = $("cmd").disabled = unavailable || (mode !== "shell" && mode !== "console");
  $("streamToggle").textContent = streamEnabled ? "Pause" : "Resume";
  $("preview").disabled = Boolean(port) || $("connect").disabled;
  if (port) $("connectionLabel").textContent = $("connect").textContent === "Disconnect"
    ? (mode === "shell" && !streamEnabled ? "Paused" : "Connected")
    : "Connecting";
  $("connectionLabel").parentElement.dataset.state = awaitingFirmware || (port && $("connect").disabled)
    ? "busy" : port ? "live" : "idle";
  if (awaitingFirmware) $("connectionLabel").textContent = "Detecting firmware";
  else if (!port && !document.body.dataset.source) $("connectionLabel").textContent = "Disconnected";
}

function resetPanelSession() {
  streamEnabled = true;
  integratedBle = false;
  $("sensorCheckStatus").textContent = "";
  integratedWifi = false;
  boardIdentified = false;
  $("shellWifiStatus").textContent = "";
  $("shellWifiRows").replaceChildren();
  startedRadarHere = false;
  scanNumber = 0;
  wifiResults.clear();
  $("wifiRows").replaceChildren();
  $("wifiStatus").textContent = "Waiting for scan output.";
  gestureScores.clear();
  gestureCount = 0;
  $("gestureLabel").textContent = "–";
  $("gestureStatus").textContent = "Waiting for model output.";
  $("gestureScores").replaceChildren();
  resetProfiler();
  $("bleUartStatus").textContent = "Waiting for demo output. Press SW2 to replay startup messages.";
  $("boardDetails").textContent = "";
  $("panelError").hidden = true;
  $("radarDetails").textContent = "Radar starts off after boot.";
  $("magDetails").textContent = $("i2cResults").textContent = $("registerResults").textContent = "";
  $("log").textContent = "";
  $("btnState").classList.remove("pressed");
  [$("led1"), $("led2")].forEach(button => button.classList.remove("on"));
  resetVisualSession();
  $("mtilt").textContent = "";
  $("fw").textContent = "Connecting…";
}

async function requestPanel(command, predicate) {
  const reply = await expect(d => predicate(d) || d.ok === false, 3500, () => send(command));
  if (!reply) throw Error("No reply to " + command);
  if (reply.ok === false) throw Error(reply.err || "Board rejected " + command);
  return reply;
}

const ack = command => requestPanel(command, d => d.cmd === command || d.cmd === command.split(" ").slice(0, 2).join(" "));
function panelAction(id, action) {
  $(id).onclick = async () => {
    if (!port || awaitingFirmware || $("mode").value !== "shell" || panelBusy || switching) return;
    panelBusy = true;
    $("panelError").hidden = true;
    syncPanelControls();
    try { await action(); }
    catch (error) {
      log(error.message);
      $("panelError").textContent = error.message;
      $("panelError").hidden = false;
    } finally {
      panelBusy = false;
      syncPanelControls();
    }
  };
}

function finishRecording() {
  if (!recording) return;
  recording = false;
  $("record").textContent = "Record";
  $("record").classList.remove("on");
  $("recordStatus").textContent = captured.length + " records ready to export";
  $("export").disabled = !captured.length;
}

function capturePacket(packet, kind) {
  if (!recording) return;
  captured.push({host_time: new Date().toISOString(), kind, ...packet});
  if (captured.length >= maxSamples) finishRecording();
  else if (captured.length % 10 === 0) $("recordStatus").textContent = captured.length + " records";
}

function handlePanelPacket(d) {
  if (d.cmd === "radar off") {
    startedRadarHere = false;
    radarLive = false;
    profile = null;
    Object.assign(telemetry.latest, {radar_live:0, presence:0, range_m:null, snr:null, motion:null});
    requestRender();
  }
  if (d.fw) {
    integratedBle = d.ver === "0.6.2-dev";
    integratedWifi = d.ver === "0.6.1-dev" || integratedBle;
    boardIdentified = true;
    syncPanelControls();
    $("boardDetails").textContent = [d.board, d.core, "uptime " + Math.round(d.uptime_ms / 1000) + " s",
      "UART frame errors " + (d.rx_frame_err ?? "–"), "mic overruns " + (d.mic_overflows ?? "–")].join(" · ");
  }
  if (d.cmd === "workbench") {
    $("boardDetails").textContent += " · " + (d.stream_period_ms ? d.stream_period_ms + " ms stream interval" : "stream paused") +
      " · radar " + (d.radar_enabled ? "enabled" : "off") + " · " + d.mic_channels + " mic channels";
  }
  if (d.radar) {
    $("radarDetails").textContent = "Diagnostics at frame " + d.frames + " · " + d.spi_overflows +
      " SPI overflows · " + d.stalls + " stalls";
    if (Number.isFinite(d.thr)) $("radarThreshold").value = d.thr;
    if (Number.isFinite(d.hold_ms)) $("radarHold").value = d.hold_ms;
  }
}

function handleDemoLine(raw) {
  const line = raw.replace(/\x1b\[[0-?]*[ -/]*[@-~]/g, "").trim();
  if (!line) return;
  requestRender();
  log(line);
  if ($("mode").value === "wifi") {
    if (/^Scanning (?:without|for|in)\b/i.test(line)) {
      scanNumber += 1;
      wifiResults.clear();
      $("wifiRows").replaceChildren();
      $("wifiStatus").textContent = "Scan " + scanNumber + " · " + line;
    }
    const accessPoint = /^\d+\s+(.+?)\s+(-?\d+)\s+(\d+)\s+((?:[0-9a-f]{2}:){5}[0-9a-f]{2})\s+(.+)$/i.exec(line);
    if (accessPoint) {
      const [, ssid, rssi, channel, address, security] = accessPoint;
      let row = wifiResults.get(address);
      if (!row && wifiResults.size < 100) {
        row = $("wifiRows").insertRow();
        for (let col = 0; col < 5; col += 1) row.insertCell();
        wifiResults.set(address, row);
      }
      if (row) [ssid, rssi, channel, address, security].forEach((value, col) => { row.cells[col].textContent = value; });
      $("wifiStatus").textContent = (scanNumber ? "Scan " + scanNumber : "Current scan") + " · " + wifiResults.size + " access points";
    }
  } else if ($("mode").value === "ble" && /Local Bluetooth Address|Advertisement State Change|Alert Level\s*=|(?:Dis)?Connected\s*:\s*BDA/i.test(line)) {
    $("bleUartStatus").textContent = line;
    const confirmed = /Alert Level\s*=\s*([012])\b/i.exec(line);
    if (confirmed) addBleEvent(Number(confirmed[1]));
  } else if ($("mode").value === "gesture") {
    const score = /^label:\s*([^:]+):\s*score:\s*(-?\d+(?:\.\d+)?)$/i.exec(line);
    if (score && gestureScores.size < 32) gestureScores.set(score[1].trim(), score[2]);
    const output = /^Output:\s*(.+)$/i.exec(line);
    if (output) {
      addGestureFrame(gestureScores);
      $("gestureLabel").textContent = output[1];
      $("gestureStatus").textContent = ++gestureCount + " outputs in this session";
      $("gestureScores").replaceChildren();
      for (const [label, value] of gestureScores) {
        const row = $("gestureScores").insertRow();
        row.insertCell().textContent = label;
        row.insertCell().textContent = value;
      }
      gestureScores.clear();
    }
  } else if ($("mode").value === "ml") {
    handleProfilerLine(line);
  }
}

function resetProfiler() {
  document.querySelectorAll("#mlCpu td, #mlNpu td").forEach(cell => { cell.textContent = "–"; });
  $("mlStatus").textContent = "Waiting for profiler output.";
}

function handleProfilerLine(line) {
  if (line.includes("Machine Learning Profiler on")) resetProfiler();
  const profile = /^PROFILE_INFO, MTB ML model profile, avg_(cpu|npu)_cyc=\s*(\d+(?:\.\d+)?)\s*,\s*peak_\1_cyc=\s*(\d+)\s*,\s*peak_\1_frame=\s*\d+\s*,\s*\1_freq_Mhz=\s*(\d+)$/i.exec(line);
  if (profile) {
    const [, processor, average, peak, clock] = profile;
    const row = $(processor.toLowerCase() === "cpu" ? "mlCpu" : "mlNpu");
    const time = Number(clock) > 0 ? (Number(average) / Number(clock)).toFixed(2) : "–";
    [average, peak, clock, time].forEach((value, index) => { row.cells[index + 1].textContent = value; });
  }
  if (/^Output\[\d+\]\s*:|^ERROR:|^Profiling task failed!/i.test(line)) $("mlStatus").textContent = line;
}

function syncBluetooth() {
  $("blePair").disabled = Boolean(alertLevel) || !navigator.bluetooth;
  $("bleDisconnect").disabled = !bleDevice?.gatt?.connected;
  document.querySelectorAll("[data-alert]").forEach(button => { button.disabled = !alertLevel; });
}

function disconnectBluetooth() {
  if (bleDevice?.gatt?.connected) bleDevice.gatt.disconnect();
  alertLevel = null;
  syncBluetooth();
}

$("mode").onchange = () => {
  stopPreview();
  if ($("mode").value !== "media") stopUsbMedia();
  else refreshMediaDevices();
  $("connectionError").hidden = true;
  if ($("mode").value !== "ble") disconnectBluetooth();
  syncPanelControls();
  selectView(view);
  $("fw").textContent = ({
    shell: "Firmware expected: e84-shell",
    media: "Preview a USB camera or inspect the kit's USB Audio Recorder input"
  })[$("mode").value] || "Connect to read the running demo";
  requestRender();
};
document.querySelectorAll("main > .card:not([data-profile]):not(.wide)").forEach(card => { card.dataset.profile = "shell"; });
$("group").onchange = () => { if (port && streamEnabled) startStreams().catch(e => log(e.message)); };
panelAction("streamToggle", async () => {
  streamEnabled = !streamEnabled;
  try { await startStreams(); }
  catch (error) { streamEnabled = !streamEnabled; throw error; }
});

panelAction("sampleOnce", async () => {
  if (streamEnabled) await requestPanel("stream off", d => d.cmd === "stream");
  try { await requestPanel("read " + $("group").value, sensorTimestamp); }
  finally { if (streamEnabled) await startStreams(); }
});
panelAction("sensorCheck", async () => {
  const status = $("sensorCheckStatus");
  status.textContent = "Reading board sensors…";
  const wasStreaming = streamEnabled;
  try {
    if (wasStreaming) await requestPanel("stream off", d => d.cmd === "stream");
    const sample = await requestPanel("read all", sensorTimestamp);
    const vector = values => Array.isArray(values) && values.length > 0 && values.every(Number.isFinite);
    const checks = [
      ["Motion", vector(sample.acc) && vector(sample.gyr)],
      ["Temperature and humidity", Number.isFinite(sample.temp) && Number.isFinite(sample.rh)],
      ["Pressure", Number.isFinite(sample.press_hpa)],
      ["Magnetometer", vector(sample.mag)],
      ["Microphones", vector(sample.mic_db)],
      ["Board I/O", Number.isFinite(sample.btn) && vector(sample.led) && vector(sample.rgb)],
    ];
    status.textContent = checks.map(([name, pass]) => name + (pass ? " ✓" : " unavailable")).join(" · ")
      + (sample.radar_live ? " · Radar live ✓" : " · Radar inactive. Enable it in the Radar tab to check it.");
  } catch (error) {
    status.textContent = "Sensor check did not finish.";
    throw error;
  } finally {
    if (wasStreaming) await startStreams();
  }
});
$("record").onclick = () => {
  if (recording) { finishRecording(); return; }
  captured = [];
  recording = true;
  $("recordStatus").textContent = "Recording up to " + maxSamples + " records";
  $("record").textContent = "Stop recording";
  $("record").classList.add("on");
  $("export").disabled = true;
};
$("export").onclick = () => {
  const file = new Blob(captured.map(sample => JSON.stringify(sample) + "\n"), {type: "application/x-ndjson"});
  const url = URL.createObjectURL(file);
  const link = document.createElement("a");
  link.download = "e84-sensors-" + Date.now() + ".jsonl";
  link.href = url;
  link.click();
  setTimeout(() => URL.revokeObjectURL(url), 1000);
};
for (const n of [1,2]) {
  panelAction("led" + n, async () => {
    const state = ledState[n - 1] ? 0 : 1;
    await requestPanel("led " + n + " " + state, d => d.cmd === "led");
    ledState[n - 1] = state;
    $("led" + n).classList.toggle("on", Boolean(state));
    const current = telemetry.latest.led || [null,null];
    telemetry.latest.led = current.map((value,index) => index === n - 1 ? state : value);
    requestRender();
  });
}
document.querySelectorAll("[data-rgb]").forEach(button => panelAction(button.id, async () => {
  const values = button.dataset.rgb;
  await requestPanel("rgb " + values, d => d.cmd === "rgb");
  telemetry.latest.rgb = values.split(" ").map(Number);
  requestRender();
}));
panelAction("boardInfo", async () => {
  const info = await requestPanel("info", d => Boolean(d.fw));
  if (/^0\.6\./.test(info.ver)) await requestPanel("workbench", d => d.cmd === "workbench");
});
panelAction("scanI2c", async () => {
  const d = await requestPanel("i2cscan", d => Array.isArray(d.i2c));
  $("i2cResults").textContent = d.i2c.join(", ") || "No addresses acknowledged";
  const known = {"0x18":"Audio codec", "0x44":"SHT40", "0x68":"BMI270", "0x77":"DPS368"};
  const addresses = [...new Set([...Object.keys(known), ...d.i2c])].sort();
  $("busMap").replaceChildren(...addresses.map(addr => {
    const node = document.createElement("span");
    const found = d.i2c.includes(addr);
    node.classList.toggle("active", found);
    node.textContent = [addr, known[addr], found ? "ACK" : "No reply"].filter(Boolean).join(" · ");
    return node;
  }));
});
panelAction("readI2c", async () => {
  const address = $("i2cAddress").value.trim().replace(/^0x/i, "");
  const register = $("i2cRegister").value.trim().replace(/^0x/i, "");
  const count = $("i2cLength").valueAsNumber;
  if (!/^[0-9a-f]{1,2}$/i.test(address) || !/^[0-9a-f]{1,2}$/i.test(register) ||
      Number.parseInt(address, 16) < 8 || Number.parseInt(address, 16) > 119 ||
      !Number.isInteger(count) || count < 1 || count > 64) {
    throw Error("Use a hex address from 08 to 77, a hex register, and 1–64 bytes.");
  }
  const d = await requestPanel("i2cr " + address + " " + register + " " + count, d => Array.isArray(d.data));
  $("registerResults").textContent = d.addr + " register " + d.reg + " · " +
    d.data.map(byte => byte.toString(16).padStart(2, "0")).join(" ");
});
panelAction("radarOn", async () => {
  await ack("radar on");
  startedRadarHere = true;
  await requestPanel("radar", d => Boolean(d.radar));
});
panelAction("radarOff", async () => {
  await ack("radar off");
  $("radarDetails").textContent = "Radar stopped";
});
panelAction("radarStatus", async () => {
  const reply = await expect(d => d.radar || d.ok === false, 3500, () => send("radar"));
  if (reply?.err?.startsWith("radar off")) $("radarDetails").textContent = "Radar is off";
  else if (!reply || reply.ok === false) throw Error(reply?.err || "No radar status reply");
});
panelAction("radarApply", async () => {
  if (!$("radarThreshold").checkValidity() || !$("radarHold").checkValidity() ||
      !Number.isFinite($("radarThreshold").valueAsNumber) || !Number.isInteger($("radarHold").valueAsNumber)) {
    throw Error("Use a positive threshold through 1000 and a hold time from 0 to 600000 ms.");
  }
  await ack("radar thr " + $("radarThreshold").valueAsNumber);
  await ack("radar hold " + $("radarHold").valueAsNumber);
  await requestPanel("radar", d => Boolean(d.radar));
});
for (const [id, cmd] of [["magStart","mag cal start"],["magStop","mag cal stop"],["magClear","mag cal clear"],["magStatus","mag"]]) {
  panelAction(id, async () => {
    // The calibration operations return their own result field before the next status read.
    if (cmd !== "mag") await requestPanel(cmd, d => d.cmd === cmd);
    const {mag} = await requestPanel("mag", d => d.mag && !("t" in d));
    const calibration = mag.cal.active ? "collecting" : mag.cal.valid ? "valid" : "none";
    $("magDetails").textContent = `${mag.sensor} ${mag.ok ? "ready" : "unavailable"} · I3C ${mag.dyn} · ${mag.odr_hz} Hz · calibration ${calibration} · ${mag.errors.read} read errors`;
  });
}
$("blePair").onclick = async () => {
  $("blePair").disabled = true;
  try {
    bleDevice = await navigator.bluetooth.requestDevice({filters:[{name:"Find Me Target"}], optionalServices:[alertService]});
    if ($("mode").value !== "ble" && !($("mode").value === "shell" && integratedBle)) {
      disconnectBluetooth();
      return;
    }
    const server = await bleDevice.gatt.connect();
    bleDevice.addEventListener("gattserverdisconnected", () => {
      alertLevel = null;
      $("bleGattStatus").textContent = "Bluetooth disconnected.";
      syncBluetooth();
    }, {once:true});
    const service = await server.getPrimaryService(alertService);
    alertLevel = await service.getCharacteristic(alertCharacteristic);
    $("bleGattStatus").textContent = "Connected to " + bleDevice.name;
  } catch (error) {
    disconnectBluetooth();
    $("bleGattStatus").textContent = error.message;
  } finally {
    syncBluetooth();
  }
};
$("bleDisconnect").onclick = disconnectBluetooth;
document.querySelectorAll("[data-alert]").forEach(button => {
  button.onclick = async () => {
    if (!alertLevel) return;
    try {
      await alertLevel.writeValueWithoutResponse(Uint8Array.of(Number(button.dataset.alert)));
      $("bleGattStatus").textContent = "Sent alert level " + button.dataset.alert;
      if ($("mode").value === "shell" && integratedBle && port && !panelBusy) {
        const sample = await requestPanel("ble", d => d.cmd === "ble");
        $("bleGattStatus").textContent += " · board reports " + sample.alert;
      }
    } catch (error) { $("bleGattStatus").textContent = error.message; }
  };
});
if (!navigator.bluetooth) $("bleGattStatus").textContent = "Browser Bluetooth is unavailable. Use a BLE client with Immediate Alert Service.";
syncBluetooth();
syncPanelControls();

panelAction("shellWifiScan", async () => {
  const rows = $("shellWifiRows");
  const status = $("shellWifiStatus");
  rows.replaceChildren();
  wifiScanning = true;
  syncPanelControls();
  status.textContent = "Scanning…";
  try {
    await requestPanel("wifi scan", d => d.cmd === "wifi scan");
    const deadline = performance.now() + 20000;
    while (performance.now() < deadline && port) {
      const data = await requestPanel("wifi next", d => ["wifi", "wifi next"].includes(d.cmd));
      if (data.cmd === "wifi next") {
        const bytes = Uint8Array.from(data.ssid_hex.match(/../g) || [], byte => parseInt(byte, 16));
        const row = rows.insertRow();
        for (const value of [new TextDecoder().decode(bytes) || "(hidden)", data.bssid, data.rssi, data.channel]) {
          row.insertCell().textContent = value;
        }
      } else if (!data.busy && !data.queued) {
        if (data.result) throw Error("Radio returned " + data.result);
        status.textContent = rows.rows.length + (rows.rows.length === 1 ? " access point" : " access points") + (data.dropped ? " · " + data.dropped + " dropped" : "");
        return;
      } else if (!data.queued) {
        await new Promise(resolve => setTimeout(resolve, 250));
      }
    }
    throw Error("Wi-Fi scan did not finish");
  } catch (error) {
    status.textContent = error.message;
    throw error;
  } finally {
    wifiScanning = false;
  }
});
panelAction("bleStart", async () => {
  const status = $("bleUartStatus");
  status.textContent = "Starting Bluetooth…";
  let state = await requestPanel("ble on", d => d.cmd === "ble");
  for (let attempt = 0; !state.ready && !state.result && attempt < 20; attempt++) {
    await new Promise(resolve => setTimeout(resolve, 300));
    state = await requestPanel("ble", d => d.cmd === "ble");
  }
  status.textContent = state.ready ? "Advertising as Find Me Target." : "Bluetooth did not start.";
});
