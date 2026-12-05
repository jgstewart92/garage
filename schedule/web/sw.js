"use strict";
const cacheName = "schedule-web-0.3.1-v8";
const assets = [
  "./",
  "./index.html",
  "./garage.css",
  "./native-bridge.js",
  "./date-engine.js",
  "./model.js",
  "./store.js",
  "./app.js",
  "./can-log.js",
  "./logger-engine.js",
  "./logger.js",
  "./manifest.webmanifest",
  "./icon-192.png",
  "./icon-512.png",
  "./vehicle-template.csv",
];
self.addEventListener(
  "install",
  (event) =>
    event.waitUntil(caches.open(cacheName).then((c) => c.addAll(assets)).then(() => self.skipWaiting())),
);
self.addEventListener(
  "activate",
  (event) =>
    event.waitUntil(
      caches.keys().then((names) =>
        Promise.all(
          names.filter((n) => n.startsWith("schedule-web-") && n !== cacheName).map((n) => caches.delete(n)),
        )
      ).then(() => self.clients.claim()),
    ),
);
self.addEventListener("fetch", (event) => {
  const url = new URL(event.request.url);
  if (event.request.method !== "GET" || url.origin !== location.origin || url.pathname.startsWith("/api/")) {
    return;
  }
  if (event.request.mode === "navigate") {
    event.respondWith(
      fetch(event.request).catch(() => caches.match(new URL("./index.html", registration.scope).href)),
    );
    return;
  }
  if (assets.some((n) => new URL(n, registration.scope).pathname === url.pathname)) {
    event.respondWith(caches.match(event.request).then((c) => c || fetch(event.request)));
  }
});
