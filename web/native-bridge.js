"use strict";
(() => {
  if (window.ScheduleAndroid) {
    window.scheduleNative = {
      request(method, path, body) {
        return JSON.parse(ScheduleAndroid.request(method, path, body === null ? "" : JSON.stringify(body)));
      },
      saveFile(name, text, mime) { return ScheduleAndroid.saveFile(name, text, mime); }
    };
  } else if (window.webkit?.messageHandlers?.scheduleFile) {
    // The Apple container serves the garage through its private loopback SQLite host.
    window.scheduleFiles = {saveFile: (name,text,mime) => window.webkit.messageHandlers.scheduleFile.postMessage({name,text,mime})};
  }
})();
