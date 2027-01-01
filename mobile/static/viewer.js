import { createAlerts } from "./alerts.js";

const byId = id => document.getElementById(id);
const login = byId("login");
const pending = byId("pending");
const viewer = byId("viewer");
const player = byId("player");
const display = byId("screen").getContext("2d", {alpha: false});
const capture = byId("capture");
const snapshot = byId("snapshot");
const fullscreen = byId("fullscreen");
const alerts = createAlerts(api, showPhoto, sessionExpired, () => expand(false));
let photoUrl, latest, socket, retry, stale, silent;
let generation = 0, frameId = 0, backoff = 500, signingOut = false;

function expand(enabled) {
  player.classList.toggle("expanded", enabled);
  fullscreen.querySelector("span").textContent = enabled ? "退出全屏" : "全屏";
  if (!enabled && document.fullscreenElement === player) document.exitFullscreen().catch(() => {});
}

fullscreen.onclick = () => {
  const enabled = !player.classList.contains("expanded");
  expand(enabled);
  // The CSS layout also works when the browser declines native fullscreen.
  if (enabled && document.fullscreenEnabled) player.requestFullscreen().catch(() => {});
};
document.addEventListener("fullscreenchange", () => {
  if (!document.fullscreenElement) expand(false);
});
document.addEventListener("keydown", event => {
  if (event.key === "Escape" && !snapshot.open) expand(false);
});

function clearPhoto() {
  if (snapshot.open) snapshot.close();
  if (photoUrl) URL.revokeObjectURL(photoUrl);
  photoUrl = null;
  byId("photo").removeAttribute("src");
  byId("photo").alt = "";
  byId("photoTitle").textContent = "";
  byId("photoCaption").textContent = "";
  byId("download").removeAttribute("href");
  byId("download").removeAttribute("download");
}

function showPhoto(blob, item = null) {
  if (snapshot.open) return;
  photoUrl = URL.createObjectURL(blob);
  byId("photoTitle").textContent = item?.title ?? "画面截图";
  byId("photoCaption").textContent = item?.caption ?? "也可以长按图片保存到相册";
  byId("photo").alt = byId("photoTitle").textContent;
  byId("photo").src = photoUrl;
  byId("download").href = photoUrl;
  byId("download").download = "aiView-" + (item ? "alert-" + item.id : Date.now()) + ".jpg";
  byId("download").textContent = item ? "下载抓拍" : "下载截图";
  snapshot.showModal();
}
capture.onclick = () => {
  // Freeze the displayed JPEG, independent of later frames. No server-side save.
  if (latest) showPhoto(latest);
};
byId("closePhoto").onclick = () => snapshot.close();
snapshot.onclose = clearPhoto;

function status(message, live = false) {
  if (live && !capture.disabled) return;
  const badge = byId("status");
  if (badge.textContent !== message) badge.textContent = message;
  badge.classList.toggle("live", live);
  byId("waiting").hidden = live;
  capture.disabled = !live;
  if (!live) {
    ++frameId;
    latest = null;
    clearTimeout(stale);
    display.clearRect(0, 0, 640, 480);
  }
}

// Invalidate any in-flight image decode, session lookup or previous socket.
function stop() {
  ++generation;
  clearTimeout(retry);
  clearTimeout(silent);
  if (socket) socket.close();
  socket = null;
  status("正在连接");
  clearPhoto();
}

function show(panel) {
  for (const view of [pending, login, viewer]) view.hidden = view !== panel;
  byId("logout").hidden = panel !== viewer;
  byId("network").hidden = panel === viewer;
  if (panel !== viewer) {
    expand(false);
    alerts.stop();
  }
}

function sessionExpired() {
  stop();
  show(login);
  byId("error").textContent = "登录已过期，请重新登录";
}

function reconnect() {
  stop();
  if (document.hidden) return;
  pending.textContent = signingOut ? "退出尚未完成，正在重试…" : "连接中断，正在重试…";
  status("正在重连");
  retry = setTimeout(checkSession, backoff);
  backoff = Math.min(10000, backoff * 2);
}

async function receive(ws, data) {
  clearTimeout(silent);
  silent = setTimeout(reconnect, 15000);
  if (data === "offline") {
    status("摄像头离线");
    backoff = 500;
    return;
  }
  const id = ++frameId;
  const jpeg = data.slice(0, data.size, "image/jpeg");
  const image = new Image();
  image.src = URL.createObjectURL(jpeg);
  try {
    await image.decode();
    if (ws !== socket || ws.readyState !== WebSocket.OPEN) return;
    if (id === frameId) {
      display.drawImage(image, 0, 0);
      latest = jpeg;
      backoff = 500;
      status("直播中", true);
      clearTimeout(stale);
      stale = setTimeout(() => status("画面已中断"), 2000);
    }
    // Request only one new frame after decoding, even on slow phones.
    ws.send("next");
  } finally {
    URL.revokeObjectURL(image.src);
  }
}

function connect() {
  login.reset();
  byId("error").textContent = "";
  show(viewer);
  alerts.start();
  const ws = new WebSocket("wss://" + location.host + "/api/live");
  socket = ws;
  silent = setTimeout(reconnect, 15000);
  ws.onmessage = event => {
    if (ws === socket) receive(ws, event.data).catch(() => {
      if (ws === socket) reconnect();
    });
  };
  ws.onclose = event => {
    if (ws !== socket) return;
    if (event.code === 4001) sessionExpired();
    else reconnect();
  };
}

async function api(path, data) {
  const controller = new AbortController();
  const timeout = setTimeout(() => controller.abort(), 8000);
  try {
    const options = {cache: "no-store", signal: controller.signal};
    if (data) {
      options.method = "POST";
      options.headers = {"Content-Type": "application/json"};
      options.body = JSON.stringify(data);
    }
    const response = await fetch("/api/" + path, options);
    return path === "session" && response.ok ? await response.json() : response;
  } finally {
    clearTimeout(timeout);
  }
}

async function checkSession() {
  stop();
  if (document.hidden) return;
  const id = generation;
  try {
    if (signingOut) {
      await alerts.unsubscribe();
      if (id !== generation) return;
      const response = await api("logout", {});
      if (id !== generation) return;
      if (!response.ok && response.status !== 401) throw new Error();
      signingOut = false;
    } else {
      const session = await api("session");
      if (id !== generation) return;
      if (session.authenticated) return connect();
      if (session.authenticated !== false) throw new Error();
    }
    byId("submit").disabled = false;
    show(login);
  } catch {
    if (id === generation) reconnect();
  }
}

login.onsubmit = async event => {
  event.preventDefault();
  if (byId("submit").disabled) return;
  const id = generation;
  const error = byId("error");
  error.textContent = "";
  byId("submit").disabled = true;
  try {
    const response = await api("login", {password: byId("password").value});
    if (id !== generation) return;
    if (response.ok) {
      backoff = 500;
      connect();
    } else if (response.status === 429) error.textContent = "尝试次数过多，请稍后再试";
    else if ([400, 401, 413].includes(response.status)) error.textContent = "查看密码错误，请重试";
    else throw new Error();
  } catch {
    if (id === generation) error.textContent = "登录失败，请检查网络后重试";
  } finally {
    byId("submit").disabled = false;
  }
};

byId("logout").onclick = () => {
  signingOut = true;
  pending.textContent = "正在退出…";
  show(pending);
  checkSession();
};

// Do not leave a live stream or a frozen front-door image in a hidden page.
function suspend() {
  stop();
  alerts.stop();
}
window.addEventListener("pagehide", suspend);
window.addEventListener("pageshow", event => { if (event.persisted) checkSession(); });
document.addEventListener("visibilitychange", () => document.hidden ? suspend() : checkSession());
checkSession();
