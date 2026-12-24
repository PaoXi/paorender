// Starts the browser for all tests: Chromium, or Firefox with BROWSER=firefox. Always headless with a throwaway profile.
import p from 'puppeteer-core';
export const firefox = process.env.BROWSER === 'firefox';
export default { launch(o = {}) {
  if (!firefox) return p.launch(o);
  const gpu = !(o.args ?? []).includes('--disable-gpu');
  const soft = (o.args ?? []).some(a => /swiftshader/.test(a));   // Firefox on Linux: Mesa's software renderer
  return p.launch({ ...o, env: { ...process.env, ...(soft ? { LIBGL_ALWAYS_SOFTWARE: '1' } : {}) }, browser: 'firefox', executablePath: process.env.FIREFOX || '/usr/bin/firefox', args: [], protocolTimeout: 900000, extraPrefsFirefox: { 'webgl.disabled': !gpu, ...(gpu ? { 'webgl.force-enabled': true } : {}) } });
} };
