"use strict";

// No fetch handler or cache. Viewing a photo always requires a live session.
self.addEventListener("push", event => {
  event.waitUntil(self.registration.showNotification("aiView · 门锁提醒", {
    body: "检测到连续开锁验证失败，连接门锁 Wi-Fi 后可查看记录。",
    tag: "team12-unlock",
    renotify: true
  }));
});

self.addEventListener("notificationclick", event => {
  event.notification.close();
  event.waitUntil((async () => {
    const windows = await self.clients.matchAll({type: "window", includeUncontrolled: true});
    const viewer = windows.find(client => new URL(client.url).pathname === "/");
    if (viewer) {
      await viewer.focus();
      viewer.postMessage("open-alerts");
    } else {
      await self.clients.openWindow("/#alerts");
    }
  })());
});
