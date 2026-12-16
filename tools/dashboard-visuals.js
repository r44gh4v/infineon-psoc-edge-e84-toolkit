"use strict";

const styles = getComputedStyle(document.documentElement);
const color = name => styles.getPropertyValue("--" + name).trim();
const muted = color("muted"), textColor = color("fg"), lineColor = color("line");
const signal = color("signal"), green = color("green"), amber = color("amber"), violet = color("violet"), red = color("red");
const palette = [signal, violet, amber, green, red];
const number = (value, digits = 1) => Number.isFinite(value) ? value.toFixed(digits) : "—";
const trace = (key, name, colorValue = signal, index) => ({key, name, color: colorValue, index});
const vector = (key, names = ["X", "Y", "Z"]) => names.map((name, i) => trace(key, name, palette[i], i));
const chartSources = {
  motion: [["Acceleration · m/s²", vector("acc")], ["Angular rate · °/s", vector("gyr")]],
  temperature: [["Air temperature · °C", [trace("temp", "SHT40", green)]]],
  humidity: [["Relative humidity · %", [trace("rh", "SHT40", green)]]],
  age: [["Reading age · ms", [trace("rh_age_ms", "Cache age")]]],
  pressure: [["Pressure · hPa", [trace("press_hpa", "DPS368", green)]]],
  altitude: [["ISA altitude · m", [trace("alt_m", "Altitude")]]],
  barometerTemp: [["Sensor temperature · °C", [trace("press_temp", "DPS368", green)]]],
  audio: [
    ["RMS and peak · dBFS", [...vector("mic_db", ["CH0 RMS", "CH1 RMS"]), trace("mic_peak_db", "CH0 peak", amber, 0), trace("mic_peak_db", "CH1 peak", violet, 1)]],
    ["Zero-crossing estimate · Hz", [trace("mic_zc_hz", "Estimate")]],
    ["Samples per update", [trace("mic_n", "Samples", green)]]
  ],
  radar: [
    ["Strongest motion peak · m", [trace("range_m", "Peak range", amber)]],
    ["Motion SNR · ratio", [trace("snr", "SNR", green)]],
    ["Motion amplitude · native units", [trace("motion", "Amplitude", amber)]],
    ["Presence and valid frames", [trace("presence", "Presence", amber), trace("radar_live", "Valid", green)], [0, 1]],
    ["Frame counter", [trace("frames", "Frames")]]
  ],
  compass: [
    ["Magnetic field · µT", vector("mag")],
    ["Heading · °", [trace("heading", "Heading", green)], [0, 360]],
    ["Sensor temperature · °C", [trace("mag_temp", "BMM350")]],
    ["Compass flags", [trace("tilt_ok", "Tilt compensation", green), trace("mag_cal", "Calibrated", amber)], [0, 1]]
  ],
  io: [
    ["Input and output states", [trace("btn", "SW1", amber), trace("led", "LED1", green, 0), trace("led", "LED2", signal, 1)], [0, 1]],
    ["RGB channels", [trace("rgb", "Red", red, 0), trace("rgb", "Green", green, 1), trace("rgb", "Blue", signal, 2)], [0, 1]]
  ]
};

let telemetry = new DashboardData();
let view = "overview";
let previewing = false;
let replaying = false;
let dirty = true;
let demoStart = 0, demoLast = 0, demoRadar = 0;
let demoFrame = 0;
const gestureFrames = [];
const bleEvents = [];
const plots = new Map();
const tracePanels = [];
const coverageNames = {motion:"IMU", climate:"SHT40", pressure:"DPS368", compass:"BMM350", audio:"PDM", radar:"Radar", gpio:"I/O"};
const coverageNodes = Object.entries(coverageNames).map(([key, name]) => {
  const node = document.createElement("span");
  node.textContent = name;
  $("sampleCoverage").append(node);
  return {key, name, node};
});

function requestRender() { dirty = true; }
function addTelemetry(packet) {
  const data = telemetry.sample(packet);
  if (!data) return false;
  if (has(data, "radar_live")) radarLive = data.radar_live === 1;
  requestRender();
  return true;
}
function addRadarProfile(packet) {
  const frame = telemetry.profile(packet);
  requestRender();
  return frame;
}
function resetVisualSession() {
  telemetry.reset();
  gestureFrames.length = bleEvents.length = 0;
  radarLive = false;
  profile = null;
  $("busMap").replaceChildren();
  $("packet").textContent = "Waiting for telemetry.";
  $("copyPacket").disabled = true;
  $("copyStatus").textContent = "";
  $("replayStatus").textContent = "";
  requestRender();
}

function selectView(id, focus = false) {
  const target = $("view-" + id);
  if (!target) return;
  view = id;
  const shell = $("mode").value === "shell";
  document.querySelectorAll("[data-view-panel]").forEach(panel => {
    const uart = panel.dataset.viewPanel === "data" && !shell && $("mode").value !== "media";
    panel.hidden = !uart && (!shell || panel.dataset.viewPanel !== view);
  });
  const buttons = document.querySelectorAll('[role="tab"]');
  buttons.forEach(button => {
    const selected = button.dataset.openView === id;
    button.setAttribute("aria-selected", String(selected));
    button.tabIndex = selected ? 0 : -1;
  });
  if (focus && shell) $("tab-" + id).focus();
  requestRender();
}
document.querySelectorAll("[data-open-view]").forEach(button => {
  button.onclick = () => selectView(button.dataset.openView, !button.matches('[role="tab"]'));
});
document.querySelector(".tabs").addEventListener("keydown", event => {
  const buttons = [...event.currentTarget.querySelectorAll('[role="tab"]')];
  const i = buttons.indexOf(event.target);
  const offset = {ArrowLeft: -1, ArrowRight: 1}[event.key];
  if (i < 0 || (offset == null && !["Home","End"].includes(event.key))) return;
  event.preventDefault();
  const next = event.key === "Home" ? 0 : event.key === "End" ? buttons.length - 1 : (i + offset + buttons.length) % buttons.length;
  selectView(buttons[next].dataset.openView, true);
});

function addChartNode(parent, title) {
  const box = document.createElement("section");
  box.className = "trace";
  const head = document.createElement("h4");
  head.textContent = title;
  const chart = document.createElement("div");
  chart.className = "chart-stage";
  chart.setAttribute("role", "img");
  chart.setAttribute("aria-label", title);
  box.append(head, chart);
  parent.append(box);
  return chart;
}
for (const [group, specs] of Object.entries(chartSources)) {
  const parent = document.querySelector('[data-charts="' + group + '"]');
  for (const [title, channels, bounds] of specs) {
    tracePanels.push({node: addChartNode(parent, title), channels, bounds});
  }
}
const gestureTimeline = addChartNode($("gestureHistory"), "Class scores over time");

function chart(node) {
  if (!node.offsetParent || !window.echarts) return null;
  let instance = plots.get(node);
  if (!instance) {
    instance = echarts.init(node, null, {renderer:"canvas", devicePixelRatio:Math.min(2, devicePixelRatio || 1)});
    plots.set(node, instance);
    new ResizeObserver(() => {
      if (node.clientWidth && node.clientHeight) instance.resize({silent:true});
    }).observe(node);
  }
  return instance;
}
const axisLabel = {color: muted, fontSize: 11, hideOverlap: true};
const ticks = {lineStyle: {color: lineColor}};
const baseOptions = {
  animation: false, color: palette, backgroundColor: "transparent",
  textStyle: {color: textColor, fontFamily: "Segoe UI, Arial"},
  tooltip: {renderMode:"richText", confine:true, backgroundColor: color("panel"), borderColor:lineColor, textStyle:{color:textColor, fontSize:12}}
};
function setPlot(node, option, waiting = "") {
  const instance = chart(node);
  if (!instance) return;
  instance.setOption({
    ...baseOptions, ...option,
    graphic: [{id:"empty", type:"text", left:"center", top:"middle", invisible: !waiting, silent:true,
      style:{text: waiting, fill:muted, font:'13px "Segoe UI"'}}]
  }, {replaceMerge:["series"], lazyUpdate:true});
}
const valueAxis = (options = {}) => ({type:"value", axisLabel, splitLine:ticks, ...options});
const categoryAxis = data => ({type:"category", data, axisLabel, axisTick:{show:false}, axisLine:{lineStyle:{color:lineColor}}});
const legend = {top:5, left:12, textStyle:{color:muted, fontSize:11}, itemWidth:11, itemHeight:6};
const lines = {left:56, right:18, top:33, bottom:31};
const floatLabel = value => String(Number(value.toPrecision(4)));
const zoom = [{id:"inside", type:"inside", zoomOnMouseWheel:"ctrl", moveOnMouseWheel:false, filterMode:"none"}];

function traces(node, samples, channels, seconds, bounds) {
  if (!node.offsetParent) return;
  const end = samples.at(-1)?.t ?? 0;
  const min = -seconds;
  const series = channels.map(({key, name, color, index}) => {
    let last = null;
    const data = [];
    for (const sample of samples) {
      const t = (sample.t - end) / 1000;
      const value = readingOf(sample, key, index);
      if (key === "heading" && last != null && value != null && Math.abs(value - last) > 180) {
        data.push([t, null]);
      }
      data.push([t, value]);
      last = value;
    }
    return {id:name, name, type:"line", data, showSymbol:false, connectNulls:false, sampling:"lttb",
      step:bounds?.[1] === 1 ? "end" : false, lineStyle:{width:1.7, color}, itemStyle:{color}};
  });
  const waiting = series.some(item => item.data.some(point => point[1] != null)) ? "" : "Waiting for readings";
  setPlot(node, {
    legend, grid:lines, dataZoom:zoom,
    tooltip:{...baseOptions.tooltip, trigger:"axis", axisPointer:{type:"line"}, valueFormatter:value => value == null ? "—" : floatLabel(Number(value))},
    xAxis:valueAxis({min, max:0, axisLabel:{...axisLabel, formatter:value => value === 0 ? "Latest" : value + " s"}}),
    yAxis:valueAxis({scale:true, min:bounds?.[0] ?? null, max:bounds?.[1] ?? null, minInterval:bounds?.[1] === 1 ? 1 : undefined}),
    series
  }, waiting);
}

function rangeProfile(node, frame, onlyMotion, limit) {
  if (!node.offsetParent) return;
  const layers = onlyMotion ? [["motion","Motion",amber]] : [["static","Reflections",muted],["motion","Motion",amber]];
  const near = Number.isFinite(limit);
  const series = layers.map(([key, name, color]) => ({
    id:name, name, type:"line", showSymbol:false, emphasis:{focus:"series"},
    lineStyle:{color, width:1.8}, itemStyle:{color},
    data: frame ? frame[key].flatMap((value, i) => (
      i * frame.bin_m > limit || (near && i === 0) ? [] : [[Number((i * frame.bin_m).toFixed(3)),value]]
    )) : []
  }));
  const far = frame ? Math.min(limit, (frame.motion.length - 1) * frame.bin_m) : 8;
  setPlot(node, {
    legend, grid:lines, dataZoom:zoom,
    tooltip:{...baseOptions.tooltip, trigger:"axis", axisPointer:{type:"line"}},
    xAxis:valueAxis({min:0, max:far, axisLabel:{...axisLabel, formatter:n => n + " m"}}),
    yAxis:valueAxis({min:0, scale:true}), series
  }, frame ? "" : "Start radar for a range profile");
}

const levels = [
  {lte:-36, color:"#292827", label:"Below −36 dB"},
  {gt:-36, lte:-24, color:"#4d463b", label:"−36 to −24 dB"},
  {gt:-24, lte:-12, color:"#88704e", label:"−24 to −12 dB"},
  {gt:-12, lte:-6, color:"#d0a36c", label:"−12 to −6 dB"},
  {gt:-6, color:"#ffe1a5", label:"Above −6 dB"}
];
function heatmap(seconds, layer, limit) {
  const {distance, ages, cells, reference} = radarWindow(telemetry.radar, layer, seconds, limit);
  const relativeScale = reference > 0 ? "Color reference: " + floatLabel(reference) + " native units = 0 dB in this view." : "Waiting for a range frame.";
  $("radarScale").textContent = "Latest profiles are at the bottom. Blank rows are gaps. Hover for exact values. " + relativeScale;
  setPlot($("radarGrid"), {
    grid:{left:66, right:18, top:19, bottom:71},
    xAxis:{...categoryAxis(distance), axisLabel:{...axisLabel, interval:Math.max(0, Math.ceil(distance.length / 8) - 1), formatter:n => Number(n).toFixed(1) + " m"}},
    yAxis:{...categoryAxis(ages), axisLabel:{...axisLabel, interval:Math.max(0, Math.floor(ages.length / 6) - 1)}},
    tooltip:{...baseOptions.tooltip, trigger:"item", formatter: point => {
      const [bin, age, db, raw] = point.value;
      return distance[bin] + " m  ·  " + ages[age] + "\nNative amplitude: " + floatLabel(raw) + "\nRelative level: " + db.toFixed(1) + " dB";
    }},
    visualMap:{type:"piecewise", dimension:2, seriesIndex:0, pieces:levels, orient:"horizontal", left:"center", bottom:3,
      itemWidth:12, itemHeight:9, itemGap:8, textStyle:{color:muted, fontSize:11}, selectedMode:false},
    series:[{id:"waterfall", type:"heatmap", data:cells, encode:{x:0,y:1,tooltip:[3,2]}, itemStyle:{borderWidth:.25,borderColor:color("inset")}}]
  }, cells.length ? "" : "Start radar to see distance over time");
}

function distanceRings(frame, layer, limit) {
  const node = $("radarGrid");
  $("radarScale").textContent = "Each ring is a distance band. Color is its strongest return relative to this profile. Bearing is unknown.";
  if (!frame) return setPlot(node,{title:{show:false},series:[]},"Start radar for distance rings");
  const reach = Math.min(limit, (frame[layer].length - 1) * frame.bin_m);
  const width = Math.max(1, Math.ceil(reach / 10));
  const bands = Array.from({length: Math.max(1, Math.ceil(reach / width))}, () => 0);
  frame[layer].forEach((value,i) => {
    const range = frame.bin_m * i;
    if (i === 0 || range > reach) return;
    const bin = Math.min(bands.length - 1, Math.floor(range / width));
    bands[bin] = Math.max(bands[bin],value);
  });
  const reference = Math.max(...bands, 0);
  const d = telemetry.latest;
  const range = d.radar_live && d.presence && layer === "motion" ? d.range_m : null;
  const peakBand = Number.isFinite(range) && range <= reach ? Math.min(bands.length - 1,Math.floor(range / width)) : null;
  const series = bands.map((n,i) => {
    const floor = i * width, cap = Math.min((i + 1) * width,reach);
    const relative = reference > 0 && n > 0 ? Math.max(-48,20 * Math.log10(n/reference)) : -48;
    const fill = levels.find(level => (level.gt == null || relative > level.gt) && (level.lte == null || relative <= level.lte)).color;
    const inner = 24 + floor / reach * 64, outer = 24 + cap / reach * 64;
    return {id:"band-" + i, type:"pie", center:["50%","52%"], radius:[inner+"%",outer+"%"],
      label:{show:false}, labelLine:{show:false}, emphasis:{scale:false},
      data:[{name:floor.toFixed(0)+"–"+Number(cap.toFixed(1))+" m",value:1, amplitude:n, relative,
        itemStyle:{color:fill,borderColor:i===peakBand?textColor:color("inset"),borderWidth:i===peakBand?2:1}}]};
  });
  setPlot(node,{
    title:{show:true,text:"Board", left:"center", top:"48%", textStyle:{color:muted,fontSize:13,fontWeight:500}},
    tooltip:{...baseOptions.tooltip, trigger:"item", formatter:p => p.name + "\nNative amplitude: " + floatLabel(p.data.amplitude)
      + "\nRelative level: " + p.data.relative.toFixed(1) + " dB"},
    series
  });
  if (peakBand != null) $("radarScale").textContent += " The outlined band contains the reported motion peak.";
}

function peakPath(seconds, limit) {
  const node = $("radarGrid");
  const frames = telemetry.latestSamples(seconds);
  const end = frames.at(-1)?.t ?? 0;
  const dots = [];
  const path = [];
  let last = null;
  for (const frame of frames) {
    const age = (end - frame.t) / 1000;
    const range = frame.radar_live ? finite(frame.range_m) : null;
    if (last != null && frame.t - last > 500) path.push([null,age]);
    path.push([range,age]);
    if (range != null && frame.presence) dots.push([range,age,frame.snr]);
    last = range == null ? null : frame.t;
  }
  const far = Number.isFinite(limit) ? limit
    : Math.max(8,...path.map(p=>p[0]??0),...telemetry.radar.slice(-1).map(p=>(p.motion.length - 1)*p.bin_m));
  $("radarScale").textContent = "Left means nearer; right means farther. The strongest peak can jump between objects. Dots show when the firmware held presence.";
  setPlot(node,{
    legend, grid:{left:65,right:18,top:36,bottom:35}, dataZoom:zoom,
    xAxis:valueAxis({min:0,max:far,axisLabel:{...axisLabel,formatter:n=>n+" m"}}),
    yAxis:valueAxis({min:0,max:seconds,axisLabel:{...axisLabel,formatter:n=>n===0?"Latest":"−"+n+" s"}}),
    tooltip:{...baseOptions.tooltip,trigger:"item",formatter:p => number(p.value[0],2) + " m · " + number(p.value[1],1)
      + " s ago" + (Number.isFinite(p.value[2]) ? "\nMotion SNR: " + number(p.value[2],1) + "×" : "")},
    series:[
      {id:"peak",name:"Strongest peak",type:"line",data:path,connectNulls:false,showSymbol:false,lineStyle:{color:muted,width:1.3},itemStyle:{color:muted}},
      {id:"present",name:"Presence held",type:"scatter",data:dots,symbolSize:5,itemStyle:{color:amber}}
    ]
  }, path.some(p=>p[0]!=null) ? "" : "Start radar and select All sensors or Radar");
}

let radarViewDrawn = null;
function renderRadar(seconds) {
  const mode = $("radarView").value;
  const layer = $("radarLayer").value;
  const limit = $("radarZoom").value === "full" ? Infinity : 8;
  const frame = telemetry.radar.at(-1);
  $("radarLayer").disabled = mode === "path";
  if (radarViewDrawn !== mode) {
    chart($("radarGrid"))?.clear();
    radarViewDrawn = mode;
    const title = {history:"Range history",rings:"Distance rings",path:"Peak path"}[mode];
    $("radarViewTitle").textContent = title;
    $("radarGrid").setAttribute("aria-label", title + " measured from the radar");
  }
  if (mode === "rings") distanceRings(frame,layer,limit);
  else if (mode === "path") peakPath(seconds,limit);
  else heatmap(seconds,layer,limit);
  rangeProfile($("cRadar"),frame,false,limit);
}

function gauge(name, value, min, max, x, colorValue, heading = false) {
  const item = Number.isFinite(value) ? [{value, name, itemStyle:{color:colorValue}}] : [{value:0, name, itemStyle:{color:"transparent"}}];
  return {id:name, type:"gauge", min, max, center:[x,"48%"], radius: heading ? "80%" : "56%",
    startAngle: heading ? 90 : 215, endAngle:heading ? -270 : -35, splitNumber:heading ? 8 : 4,
    axisLine:{lineStyle:{width:6,color:[[1,lineColor]]}}, axisTick:{show:false},
    splitLine:{length:8, lineStyle:{color:muted}}, pointer:{show:Number.isFinite(value), length:"60%", width:4},
    axisLabel:{distance:10, color:muted, formatter:n => heading ? ({0:"N",90:"E",180:"S",270:"W"})[n] || "" : n + "°"},
    title:{color:muted, offsetCenter:[0,"83%"]}, detail:{offsetCenter:[0,"56%"], fontSize:21, color:textColor, formatter:() => number(value,0) + (Number.isFinite(value) ? "°" : "")},
    data:item};
}
function motionGauges(d) {
  const a = d.acc;
  const gravity = a?.every(Number.isFinite) ? Math.hypot(...a) : 0;
  const roll = gravity > .1 ? Math.atan2(a[1], a[2]) * 180 / Math.PI : null;
  const pitch = gravity > .1 ? Math.atan2(-a[0], Math.hypot(a[1], a[2])) * 180 / Math.PI : null;
  const board = document.querySelector(".tilt-board");
  board.hidden = roll === null;
  board.style.transform = `rotateX(${pitch ?? 0}deg) rotateY(${roll ?? 0}deg)`;
  $("tiltReading").textContent = roll === null ? "Waiting for accelerometer data" :
    `Roll ${number(roll,0)}° · Pitch ${number(pitch,0)}° · Gravity estimate`;
  setPlot($("motionVisual"), {series:[gauge("Roll", roll,-180,180,"28%",signal),gauge("Pitch",pitch,-90,90,"72%",green)]});
}
function bars(node, entries, options = {}) {
  const order = entries.map(entry => entry.label);
  const sets = options.series ?? [{name:"Value", data:entries.map(entry => ({value:entry.value,itemStyle:{color:entry.color || signal}}))}];
  setPlot(node, {
    legend: sets.length > 1 ? legend : undefined,
    grid:{left:92,right:18,top:sets.length > 1 ? 35 : 13,bottom:26},
    xAxis:valueAxis({min:options.min ?? undefined, max:options.max ?? undefined}),
    yAxis:{...categoryAxis(order), inverse:true},
    tooltip:{...baseOptions.tooltip,trigger:"axis",axisPointer:{type:"shadow"}},
    series:sets.map(item => ({...item, id:item.name, type:"bar", barMaxWidth:22}))
  }, entries.length ? "" : "Waiting for readings");
}

function updateIndicators() {
  const d = telemetry.latest;
  const set = (id,n,places) => { $(id).textContent = number(n, places); };
  const highest = a => a?.length ? Math.max(...a) : null;
  const changed = [
    ["temp",d.temp,2],["rh",d.rh,2],["press",d.press_hpa,2],["alt",d.alt_m,2],["rhAge",d.rh_age_ms,0],["pressTemp",d.press_temp,2],
    ["mhead",d.heading,1],["mabs",d.mag && Math.hypot(...d.mag),1],["mtemp",d.mag_temp,2],["mx",d.mag?.[0],2],["my",d.mag?.[1],2],["mz",d.mag?.[2],2],
    ["mic0",d.mic_db?.[0],1],["mic1",d.mic_db?.[1],1],["micdb",highest(d.mic_db),1],["micpk",highest(d.mic_peak_db),1],["miczc",d.mic_zc_hz,0],
    ["rrange",d.radar_live ? d.range_m : null,2],["rsnr",d.radar_live ? d.snr : null,1],
    ["ovMotion",d.acc && Math.hypot(...d.acc),2],["ovTemperature",d.temp,1],["ovHeading",d.heading,1],["ovSound",highest(d.mic_peak_db),1],["ovPressure",d.press_hpa,1]
  ];
  ["a","g"].forEach((prefix,i) => ["x","y","z"].forEach((axis,j) => changed.push([prefix+axis,d[i===0 ? "acc":"gyr"]?.[j], i===0 ? 2 : 1])));
  changed.forEach(args => set(...args));
  const detected = d.radar_live ? (d.presence ? "Detected" : "Clear") : (startedRadarHere ? "Waiting" : port ? "Off" : "—");
  $("ovRadar").textContent = $("rpres").textContent = detected;
  $("radarFrameState").textContent = d.radar_live ? "Receiving frames · " + d.frames : "";
  $("mtilt").textContent = d.heading == null ? "" : d.tilt_ok ? "Tilt compensation active" : "Tilt compensation unavailable";
  $("btnState").textContent = d.btn == null ? "—" : d.btn ? "Pressed" : "Released";
  $("lamp1").style.background = d.led?.[0] ? green : "";
  $("lamp2").style.background = d.led?.[1] ? signal : "";
  $("lampButton").style.background = d.btn ? amber : "";
  $("lampRgb").style.background = d.rgb?.some(Boolean) ? "#" + d.rgb.map(bit => bit ? "ff" : "00").join("") : "";
  if (d.led && !previewing && !replaying) d.led.forEach((state,i) => {
    ledState[i] = state;
    $("led" + (i + 1)).classList.toggle("on", Boolean(state));
  });
  const source = previewing ? "Simulated" : replaying ? "Saved capture" : port ? (awaitingFirmware ? "Detecting firmware" : streamEnabled ? "Live serial" : "Paused") : "Disconnected";
  $("streamHealth").textContent = source + " · " + telemetry.samples.length + " buffered samples"
    + (telemetry.rejected ? " · " + telemetry.rejected + " invalid records" : "");
  for (const {key,name,node} of coverageNodes) {
    const stamp = telemetry.updated[key];
    const hasCurrent = stamp != null && (replaying || previewing || (port && performance.now() - stamp < 2500));
    node.textContent = name + " " + (stamp == null ? "· —" : hasCurrent ? "· active" : "· held");
    node.className = stamp == null ? "" : hasCurrent ? "fresh" : "held";
  }
  $("copyPacket").disabled = !telemetry.raw;
  if (view === "data" && telemetry.raw) $("packet").textContent = JSON.stringify(telemetry.raw,null,2);
}

function addGestureFrame(scores) {
  gestureFrames.push({scores:[...scores].map(([label,value]) => [label,Number(value)]), t:performance.now()});
  if (gestureFrames.length > 600) gestureFrames.shift();
  requestRender();
}
function addBleEvent(level) {
  bleEvents.push({level,t:performance.now()});
  if (bleEvents.length > 600) bleEvents.shift();
  requestRender();
}
function renderDemoMode(mode) {
  if (mode === "wifi") {
    const points = [...wifiResults.values()].map(row => [Number(row.cells[2]?.textContent),Number(row.cells[1]?.textContent)]).filter(([channel,rssi]) => channel > 0 && rssi < 0);
    setPlot($("wifiPlot"), {grid:lines, xAxis:valueAxis({min:1,minInterval:1}), yAxis:valueAxis({scale:true}),
      tooltip:{...baseOptions.tooltip,formatter:p => "Channel " + p.value[0] + " · " + p.value[1] + " dBm"},
      series:[{id:"wifi",type:"scatter", data:points.map(([x,y]) => ({value:[x,y], itemStyle:{color:x<=14?green:violet}}))}]}, points.length ? "" : "Waiting for a Wi-Fi scan");
  } else if (mode === "ble") {
    traces($("blePlot"),bleEvents,[trace("level","Alert level",green)],60,[0,2]);
  } else if (mode === "gesture") {
    const latest = gestureFrames.at(-1)?.scores || [];
    bars($("gesturePlot"),latest.map(([label,value],i)=>({label,value,color:palette[i%palette.length]})));
    const channels = latest.map(([label],i)=>trace(label,label,palette[i%palette.length]));
    const frames = gestureFrames.map(p=>({...Object.fromEntries(p.scores),t:p.t}));
    traces(gestureTimeline,frames,channels,30);
  } else if (mode === "ml") {
    const values = ["CPU","NPU"].map((label,i)=>({label,color:palette[i],value:Number($(i===0?"mlCpu":"mlNpu").cells[4].textContent)}));
    bars($("profilerPlot"),values.filter(bar => Number.isFinite(bar.value)));
  }
}

function renderDashboard() {
  const mode = $("mode").value;
  if (mode !== "shell") return renderDemoMode(mode);
  updateIndicators();
  const seconds = Number($("historyWindow").value);
  const samples = telemetry.latestSamples(seconds);
  const last = telemetry.radar.at(-1);
  if (view === "overview") {
    traces($("overviewMotion"),samples,vector("acc"),seconds);
    rangeProfile($("overviewRadar"),last,true,8);
  }
  if (view === "motion") motionGauges(telemetry.latest);
  if (view === "radar") renderRadar(seconds);
  if (view === "compass") setPlot($("compassVisual"), {series:[gauge("Magnetic heading",telemetry.latest.heading,0,360,"50%",green,true)]});
  if (view === "audio") {
    const d = telemetry.latest;
    const toBars = (values,c) => (values || [null,null]).map(value=>({value,itemStyle:{color:c}}));
    bars($("micVisual"),[{label:"Channel 0"},{label:"Channel 1"}],{min:-100,max:0,series:[
      {name:"RMS (dBFS)", data:toBars(d.mic_db,signal)}, {name:"Peak (dBFS)", data:toBars(d.mic_peak_db,green)}
    ]});
  }
  for (const {node,channels,bounds} of tracePanels) traces(node,samples,channels,seconds,bounds);
}

function previewSample(elapsed, received, withRadar = false) {
  const t = Math.round(elapsed), s = t / 1000, a = Math.sin(s / 2), b = Math.cos(s / 3.7);
  const range = 3.1 + 1.45 * Math.sin(s / 5);
  const present = Math.sin(s / 5) > -.6;
  telemetry.sample({
    t, acc:[2.9*a,2.2*b,Math.sqrt(9.81**2-(2.9*a)**2-(2.2*b)**2)],
    gyr:[32*b,20*a,6*a*b], temp:23.6+.18*a, rh:44.2+1.4*b, rh_age_ms:Math.round(t%200), press_hpa:1013.7+.4*b, press_temp:24.2+.1*a,
    alt_m:(1-((1013.7+.4*b)/1013.25)**.1903)*44330,
    mic_db:[-43+7*a,-46+6*b], mic_peak_db:[-30+9*a,-34+5*b], mic_zc_hz:340+75*b, mic_n:1600,
    mag:[24*b,28*a,32+4*a], mag_temp:23.8+.12*a, heading:(44+22*s)%360, tilt_ok:true, mag_cal:true,
    radar_live:true, presence:present, range_m:range, snr:present ? 7.2+1.3*b : 2.3+.5*a, motion:present?127+28*a:25+8*b, frames:++demoFrame,
    btn:Math.floor(s)%7===0?1:0,led:[Number(a>0),Number(b>0)],rgb:[0,Number(a>0),Number(b>0)]
  }, received);
  if (withRadar) {
    const bin_m = .326;
    const echo = (bin,center,width)=>Math.exp(-((bin*bin_m-center)**2)/width);
    telemetry.profile({bin_m,
      static:Array.from({length:64},(_,i)=>12+380*echo(i,7.2,.16)+110*echo(i,2.15,.18)),
      motion:Array.from({length:64},(_,i)=>1.5+6*Math.abs(Math.sin(i*19+s))+(present?142:18)*echo(i,range,.10)+27*echo(i,5.9,.3))
    }, received);
  }
  requestRender();
}
function stopPreview() {
  if (!previewing && !replaying) return;
  previewing = replaying = false;
  document.body.dataset.source = "";
  $("preview").textContent = "Demo data";
  $("connectionLabel").textContent = "Disconnected";
  $("captureFile").value = "";
  resetPanelSession();
  $("fw").textContent = "Connect a board or load demo data.";
}
$("preview").onclick = () => {
  if (previewing || replaying) return stopPreview();
  if (port || $("connect").disabled) return;
  resetPanelSession();
  $("connectionError").hidden = true;
  previewing = true;
  document.body.dataset.source = "demo";
  $("preview").textContent = "End demo";
  $("connectionLabel").textContent = "Simulated";
  $("fw").textContent = "Simulated telemetry. Connect a board for live measurements.";
  $("radarDetails").textContent = "Simulated presence and range bins.";
  demoStart = performance.now() - 30000;
  demoLast = demoRadar = performance.now();
  demoFrame = 0;
  for (let t = 0; t <= 30000; t += 100) previewSample(t, demoStart + t, t % 1000 === 0);
};
$("captureFile").onchange = async event => {
  const file = event.target.files[0];
  if (!file) return;
  if (port || $("connect").disabled) { $("replayStatus").textContent = "Disconnect from the board before opening a capture."; return; }
  if (file.size > 16 * 1024 * 1024) { $("replayStatus").textContent = "Choose a JSONL file under 16 MiB."; return; }
  try {
    const text = await file.text();
    if (port || $("connect").disabled || $("mode").value !== "shell") return;
    const {data,accepted} = loadCapture(text);
    if (!accepted) throw new Error("No supported telemetry or radar records.");
    stopPreview();
    resetPanelSession();
    telemetry = data;
    replaying = true;
    document.body.dataset.source = "capture";
    $("connectionLabel").textContent = "Saved capture";
    $("preview").textContent = "Close capture";
    $("fw").textContent = "Inspecting " + file.name + " from the last sample in the file.";
    $("replayStatus").textContent = accepted + " records loaded; " + data.rejected + " skipped.";
    selectView(data.radar.length ? "radar" : "overview");
  } catch (error) {
    $("replayStatus").textContent = error.message;
  } finally { event.target.value = ""; }
};
$("copyPacket").onclick = async () => {
  if (!telemetry.raw) return;
  try { await navigator.clipboard.writeText(JSON.stringify(telemetry.raw,null,2)); $("copyStatus").textContent = "Copied"; }
  catch { $("copyStatus").textContent = "Select the JSON text below to copy it."; }
};
for (const id of ["historyWindow","radarLayer","radarZoom","radarView"]) $(id).onchange = requestRender;
$("setupLink").onclick = () => $("setup").showModal();
if (location.hash === "#setup") $("setup").showModal();
$("setup").onclose = () => {
  if (location.hash === "#setup") history.replaceState(null,"",location.pathname + location.search);
};
addEventListener("resize",requestRender);

selectView("overview");
if (!window.echarts) {
  $("connectionError").textContent = "Chart assets could not load. Restart the Python dashboard and refresh this page.";
  $("connectionError").hidden = false;
}
setInterval(() => {
  const now = performance.now();
  if (previewing && now - demoLast >= 100) {
    const radarUpdate = now - demoRadar >= 1000;
    if (radarUpdate) demoRadar = now;
    demoLast = now;
    previewSample(now - demoStart,now,radarUpdate);
  }
  if (dirty || ($("mode").value === "shell" && view === "overview" && port)) {
    dirty = false;
    renderDashboard();
  }
}, 250);
