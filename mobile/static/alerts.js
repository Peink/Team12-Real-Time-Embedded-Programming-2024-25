const byId = id => document.getElementById(id);
const formatTime = new Intl.DateTimeFormat("zh-CN", {
  year: "numeric", month: "2-digit", day: "2-digit",
  hour: "2-digit", minute: "2-digit", second: "2-digit", hour12: false
});

function description(item) {
  if (item.kind === "pin") return "密码连续错误 " + item.count + " 次";
  if (item.kind === "finger") return "指纹连续未匹配 " + item.count + " 次";
  return "近距离报警";
}

function photoPath(item) {
  return "alerts/" + item.id + "/image";
}

export function createAlerts(api, showPhoto, sessionExpired, exitFullscreen) {
  const section = byId("alerts");
  const status = byId("alertStatus");
  const message = byId("alertMessage");
  const list = byId("alertList");
  const more = byId("moreAlerts");
  const refresh = byId("refreshAlerts");
  const banner = byId("alertBanner");
  const push = pushControls(api);
  let active = false, session = 0, request = 0;
  let events, retry, dismiss;
  let jump = location.hash === "#alerts";

  function openHistory() {
    jump = true;
    if (!active || document.hidden) return;
    jump = false;
    exitFullscreen();
    section.scrollIntoView({block: "start"});
    banner.hidden = true;
    if (location.hash === "#alerts") history.replaceState(null, "", "/");
  }

  banner.onclick = openHistory;
  navigator.serviceWorker?.addEventListener("message", event => {
    if (event.data === "open-alerts") openHistory();
  });

  function notify(item) {
    banner.hidden = false;
    banner.textContent = description(item) + " · 查看记录";
    clearTimeout(dismiss);
    dismiss = setTimeout(() => { banner.hidden = true; }, 8000);
  }

  async function preview(item, button) {
    const id = session;
    button.disabled = true;
    try {
      const response = await api(photoPath(item));
      if (id !== session) return;
      if (response.status === 401) return sessionExpired();
      if (!response.ok) throw new Error();
      const photo = await response.blob();
      if (id === session) {
        message.textContent = "";
        showPhoto(photo, {
          id: item.id, title: description(item), caption: formatTime.format(item.created_ms)
        });
      }
    } catch {
      if (id === session) message.textContent = "抓拍已过期或加载失败，请刷新记录";
    } finally {
      button.disabled = false;
    }
  }

  function row(item) {
    const li = document.createElement("li");
    li.dataset.id = item.id;
    const label = document.createElement("div");
    const time = document.createElement("time");
    time.dateTime = new Date(item.created_ms).toISOString();
    time.textContent = formatTime.format(item.created_ms);
    label.append(description(item), time);
    li.classList.toggle("abnormal", item.kind !== "proximity");
    if (!item.has_image) {
      const empty = document.createElement("span");
      empty.textContent = "无抓拍";
      li.append(label, empty);
    } else {
      const button = document.createElement("button");
      button.type = "button";
      const thumb = new Image(72, 54);
      thumb.loading = "lazy";
      thumb.alt = "查看抓拍";
      thumb.src = "/api/" + photoPath(item);
      button.append(label, thumb);
      button.onclick = () => preview(item, button);
      li.append(button);
    }
    return li;
  }

  const latest = () => Number(list.firstElementChild?.dataset.id ?? 0);
  async function load(append = false, catchUp = false) {
    const serial = ++request;
    const newest = latest();
    refresh.disabled = more.disabled = true;
    const cursor = append ? "&before=" + list.lastElementChild.dataset.id : "";
    try {
      const response = await api("alerts?limit=10" + cursor);
      if (serial !== request) return;
      if (response.status === 401) return sessionExpired();
      if (response.status === 404) {
        stop();
        section.hidden = false;
        section.classList.add("disabled");
        message.textContent = "在门锁端启动查看服务时加上 --alerts 可启用报警记录";
        return;
      }
      if (!response.ok) throw new Error();
      const page = await response.json();
      if (serial !== request) return;
      // Preserve live events that arrived while the history response was in flight.
      if (catchUp && list.childElementCount === page.items.length &&
          page.items.every((item, i) => item.id === Number(list.children[i].dataset.id))) {
        message.textContent = list.childElementCount ? "" : "暂无报警记录";
        more.hidden = !page.has_more;
        return;
      }
      if (!append) {
        if (catchUp && page.items[0]?.id > latest()) notify(page.items[0]);
        for (const li of Array.from(list.children)) {
          if (Number(li.dataset.id) <= newest) li.remove();
        }
      }
      const ids = new Set(Array.from(list.children, li => Number(li.dataset.id)));
      for (const item of page.items) if (!ids.has(item.id)) list.append(row(item));
      message.textContent = list.childElementCount ? "" : "暂无报警记录";
      more.hidden = !page.has_more;
    } catch {
      if (serial === request) message.textContent = "无法读取报警记录，请刷新重试";
    } finally {
      if (serial === request) refresh.disabled = more.disabled = false;
    }
  }

  function listen() {
    function reconnect() {
      events?.close();
      status.textContent = "提醒中断，正在重连";
      status.classList.remove("live");
      retry = setTimeout(listen, 5000);
    }
    if (!window.EventSource) {
      status.textContent = "定时刷新";
      retry = setTimeout(() => { load(false, true); listen(); }, 10000);
      return;
    }
    const stream = events = new EventSource("/api/events");
    stream.onopen = () => {
      if (events !== stream) return;
      status.textContent = "实时提醒中";
      status.classList.add("live");
      load(false, true);
    };
    stream.onerror = () => {
      if (events !== stream) return;
      reconnect();
      load(false, true);
    };
    stream.addEventListener("alert", event => {
      if (events !== stream) return;
      const item = JSON.parse(event.data);
      if (item.id <= latest()) return;
      list.prepend(row(item));
      if (list.childElementCount > 100) list.lastElementChild.remove();
      message.textContent = "";
      notify(item);
    });
  }

  refresh.onclick = () => load();
  more.onclick = () => load(true);
  async function start() {
    if (active) return;
    active = true;
    const id = ++session;
    section.hidden = false;
    section.classList.remove("disabled");
    status.textContent = "连接中";
    message.textContent = "正在读取记录…";
    await load();
    if (id !== session) return;
    if (jump) openHistory();
    listen();
    push.start();
  }

  function stop() {
    ++session;
    ++request;
    active = false;
    events?.close();
    events = null;
    clearTimeout(retry);
    clearTimeout(dismiss);
    push.stop();
    section.hidden = banner.hidden = more.hidden = true;
    list.replaceChildren();
    message.textContent = banner.textContent = status.textContent = "";
    status.classList.remove("live");
  }

  return {start, stop, unsubscribe: push.unsubscribe};
}

function pushControls(api) {
  const button = byId("pushToggle");
  const status = byId("pushStatus");
  let revision = 0, current;

  async function unsubscribe() {
    const subscription = current;
    if (!subscription) return true;
    // Do not block logout on a remote push provider when local revocation succeeds.
    const removing = subscription.unsubscribe().catch(() => false);
    const revoked = await api("push/unsubscribe", {endpoint: subscription.endpoint})
      .then(r => r.ok).catch(() => false);
    if (!revoked && !await removing) return false;
    if (current === subscription) current = null;
    return true;
  }

  function render() {
    button.hidden = false;
    button.disabled = false;
    button.textContent = current ? "关闭推送" : "开启推送";
    status.textContent = current ? "已开启后台推送，退出登录后停止" : "连续验证失败时，通过浏览器服务推送提醒";
  }

  async function toggle(id, manager, key) {
    button.disabled = true;
    let subscription;
    try {
      if (current) {
        if (!await unsubscribe()) throw new Error();
      } else {
        // Permission is requested only from an explicit tap, never on login.
        if (await Notification.requestPermission() !== "granted") {
          if (id === revision) status.textContent = "未获通知权限，请在系统或浏览器中允许通知";
          return;
        }
        if (id !== revision) return;
        subscription = await manager.subscribe({userVisibleOnly: true, applicationServerKey: key});
        if (id !== revision) throw new Error();
        const response = await api("push/subscribe", subscription.toJSON());
        if (!response.ok) throw new Error();
        current = subscription;
      }
      if (id === revision) render();
    } catch {
      // A local subscription alone cannot deliver alerts. Roll back a failed registration.
      if (subscription) await subscription.unsubscribe().catch(() => {});
      if (id === revision) status.textContent = "推送设置失败，请检查网络和通知权限后重试";
    } finally {
      if (id === revision) button.disabled = false;
    }
  }

  async function start() {
    const id = ++revision;
    status.textContent = "正在检查推送设置…";
    try {
      const response = await api("push");
      if (!response.ok) throw new Error();
      const config = await response.json();
      if (id !== revision) return;
      if (!config.enabled) {
        status.textContent = "门锁端未启用后台推送，打开页面可接收提醒";
        return;
      }
      if (!navigator.serviceWorker || !window.PushManager || !window.Notification) {
        status.textContent = "此浏览器暂不支持后台推送。iPhone 请先添加到主屏幕，再从主屏幕打开";
        return;
      }
      await navigator.serviceWorker.register("/sw.js");
      const worker = await navigator.serviceWorker.ready;
      const existing = await worker.pushManager.getSubscription();
      if (id !== revision) return;
      const raw = atob(config.public_key.replace(/-/g, "+").replace(/_/g, "/"));
      const key = Uint8Array.from(raw, char => char.charCodeAt(0));
      current = config.subscribed ? existing : null;
      button.onclick = () => toggle(id, worker.pushManager, key);
      render();
    } catch {
      if (id === revision) status.textContent = "无法读取推送设置，请检查证书和网络后重新加载页面";
    }
  }

  function stop() {
    ++revision;
    button.hidden = true;
    button.onclick = null;
    status.textContent = "";
  }

  return {start, stop, unsubscribe};
}
