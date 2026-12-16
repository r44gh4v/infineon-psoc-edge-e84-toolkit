"use strict";

const mediaInputs = {
  video: {picker: $("cameraDevice"), toggle: $("cameraToggle"), status: $("cameraState"), title: "video", generation: 0},
  audio: {picker: $("audioDevice"), toggle: $("audioToggle"), status: $("audioState"), title: "audio", generation: 0}
};
let mediaEnumeration = 0;

async function refreshMediaDevices() {
  const generation = ++mediaEnumeration;
  if (!navigator.mediaDevices?.enumerateDevices) {
    Object.values(mediaInputs).forEach(input => {
      input.toggle.disabled = true;
      input.status.textContent = "Use the local dashboard URL in a browser with media-device support.";
    });
    return;
  }
  try {
    const devices = await navigator.mediaDevices.enumerateDevices();
    if (generation !== mediaEnumeration) return;
    for (const [kind, input] of Object.entries(mediaInputs)) {
      const previous = input.picker.value;
      const matching = devices.filter(device => device.kind === kind + "input" && device.deviceId && device.deviceId !== "default");
      input.picker.replaceChildren(new Option("System default", ""),
        ...matching.map((device, index) => new Option(device.label || (kind === "video" ? "Camera " : "Audio input ") + (index + 1), device.deviceId)));
      if ([...input.picker.options].some(option => option.value === previous)) input.picker.value = previous;
    }
  } catch {
    if (generation !== mediaEnumeration) return;
    for (const input of Object.values(mediaInputs)) {
      input.status.textContent = "Device list unavailable. You can try the system default.";
    }
  }
}

function stopMediaInput(kind) {
  const input = mediaInputs[kind];
  input.generation++;
  input.stream?.getTracks().forEach(track => track.stop());
  input.stream = null;
  input.context?.close().catch(() => {});
  input.context = input.analyser = input.wave = input.spectrum = null;
  input.toggle.textContent = "Start " + input.title;
  input.toggle.disabled = false;
  input.picker.disabled = false;
  input.status.textContent = kind === "video" ? "Camera stopped." : "Audio stopped.";
  if (kind === "video") {
    $("cameraVideo").srcObject = null;
    $("cameraVideo").hidden = true;
  }
}

function stopUsbMedia() {
  mediaEnumeration++;
  for (const kind of Object.keys(mediaInputs)) stopMediaInput(kind);
}

async function toggleMedia(kind) {
  const input = mediaInputs[kind];
  if (input.stream) { stopMediaInput(kind); return; }
  const generation = ++input.generation;
  input.picker.disabled = input.toggle.disabled = true;
  input.status.textContent = "Waiting for browser permission…";
  try {
    const constraints = input.picker.value ? {deviceId:{exact: input.picker.value}} : {};
    let context, resume;
    if (kind === "audio") {
      context = input.context = new AudioContext();
      resume = context.resume();
      resume.catch(() => {});
      Object.assign(constraints, {echoCancellation:false, noiseSuppression:false, autoGainControl:false});
    }
    const stream = await navigator.mediaDevices.getUserMedia({[kind]:constraints});
    if (generation !== input.generation) {
      stream.getTracks().forEach(track => track.stop());
      return;
    }
    input.stream = stream;
    const track = stream.getTracks()[0];
    track.addEventListener("ended", () => {
      if (generation !== input.generation) return;
      stopMediaInput(kind);
      input.status.textContent = "The " + input.title + " source ended. Select an available input and restart it.";
    }, {once:true});
    if (kind === "video") {
      const video = $("cameraVideo");
      video.srcObject = stream;
      video.hidden = false;
      await video.play();
      if (generation !== input.generation) return;
      const {width, height, frameRate} = track.getSettings();
      const format = [width && height && width + " × " + height, frameRate && Math.round(frameRate) + " fps"].filter(Boolean).join(" · ");
      input.status.textContent = [track.label, format].filter(Boolean).join(" · ") || "Video active";
    } else {
      await resume;
      if (generation !== input.generation) return;
      const analyser = input.analyser = context.createAnalyser();
      analyser.fftSize = 1024;
      context.createMediaStreamSource(stream).connect(analyser);
      input.wave = new Float32Array(analyser.fftSize);
      input.spectrum = new Float32Array(analyser.frequencyBinCount);
      input.status.textContent = [track.label, context.sampleRate + " Hz analysis rate"].filter(Boolean).join(" · ");
    }
    input.toggle.textContent = "Stop " + input.title;
    input.toggle.disabled = false;
    refreshMediaDevices();
  } catch (error) {
    if (generation === input.generation) {
      stopMediaInput(kind);
      input.status.textContent = error.message || "Could not open the device.";
    }
  }
}

function drawUsbAudio() {
  if ($("mode").value !== "media") return;
  const {analyser, wave, spectrum, context} = mediaInputs.audio;
  const rate = context?.sampleRate || 48000;
  const frames = analyser ? wave.length : 1024;
  if (analyser) {
    analyser.getFloatTimeDomainData(wave);
    analyser.getFloatFrequencyData(spectrum);
  }
  const scope = analyser ? Array.from(wave, (n,i) => [i / rate * 1000, n]) : [];
  const fft = analyser ? Array.from(spectrum, (n,i) => [i / frames * rate / 1000, Math.max(-100,n)]) : [];
  for (const [id, samples, xmax, unit, ymin, ymax] of [
    ["pcmWave",scope,frames/rate*1000,"ms",-1,1],
    ["pcmSpectrum",fft,rate/2000,"kHz",-100,0]
  ]) {
    setPlot($(id), {grid:lines,
      xAxis:valueAxis({min:0,max:xmax,axisLabel:{...axisLabel,formatter:n => n + " " + unit}}),
      yAxis:valueAxis({min:ymin,max:ymax}),
      series:[{id,type:"line",data:samples,showSymbol:false,lineStyle:{color:green}}]
    }, analyser ? "" : "Start an audio input");
  }
}

$("mediaRefresh").onclick = refreshMediaDevices;
for (const [kind, input] of Object.entries(mediaInputs)) input.toggle.onclick = () => toggleMedia(kind);
addEventListener("pagehide", stopUsbMedia);
setInterval(drawUsbAudio, 125);
