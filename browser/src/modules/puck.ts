/* Browser half of the Newsheen puck board straddle. Two jobs, both there
 * because the puck has no screen of its own and is set up from whatever phone
 * its owner has:
 *
 *   1. keep the phone layout's windows clear of the dock (a workaround);
 *   2. say so when the browser blocks the connection the page needs.
 *
 * ── 1. Dock clearance ──
 *
 * On a narrow screen the web interface shows one window at a time, full
 * height, and draws the dock (the row of app icons) across the bottom of the
 * same area, on top of it. The last 71 pixels of every window are under the
 * dock. For most windows that hides a row or two at the end of a scroll; for
 * Messages it hides the box you type a message in, and for the CLI the line
 * you type commands on, so neither can be tapped. The puck has no screen of
 * its own and is set up from a phone, which makes that the first thing people
 * meet.
 *
 * (spangap-web: FloatingWindow.vue gives a compact window `height: 100%`,
 * Dock.vue gives `.dock-wrap--phone` `position: absolute; bottom: 0`, both
 * inside the same `.usable-area`. Seen with spangap-web ece7d9b, 2026-12-16.)
 *
 * The fix: a style rule that makes a compact window stop where the dock
 * starts. The dock's height depends on the device (it adds the safe area at
 * the bottom of a phone screen), so it is measured, not assumed, and kept in a
 * CSS variable. With no dock on the page the variable is 0 and nothing
 * changes; a wide screen never has a compact window and is not touched.
 *
 * Take this part out when spangap-web reserves the space itself: with both in
 * place there would be an empty band above the dock.
 *
 * ── 2. Blocked WebRTC ──
 *
 * The page is loaded over HTTPS, but everything it then shows comes over a
 * WebRTC data channel straight to the puck. A browser that will not hand the
 * page a local network address (WebRTC switched off, or limited to proxied
 * connections) can never open that channel. Nothing says so: the page stays
 * up with "Spangap" in the corner and every pane empty, which looks like a
 * broken puck. Seen on Vanadium, the GrapheneOS browser, whose default
 * "WebRTC IP handling policy" is "Disable non-proxied UDP".
 *
 * The check asks the browser for its own connection candidates, the way the
 * page does. The puck is reached directly (there is no relay), so a browser
 * that offers none cannot connect. Then, and only then, a notice goes up
 * with what to change. A browser that offers any candidate is left alone. */

const STYLE_ID = 'newsheen-puck-dock-clearance'
const VAR = '--newsheen-puck-dock-h'

const NOTICE_ID = 'newsheen-puck-webrtc-notice'
const PROBE_AFTER_MS = 4000     /* let the page start its own connection first */
const PROBE_WAIT_MS = 3000      /* candidates on a local network arrive in well under a second */

/* True when this browser offers the page at least one way to reach the puck. */
async function browserOffersCandidates(): Promise<boolean> {
  const RTC = (window as any).RTCPeerConnection
  if (typeof RTC !== 'function') return false
  let pc: RTCPeerConnection | null = null
  try {
    pc = new RTC() as RTCPeerConnection
    let found = false
    pc.onicecandidate = (e) => { if (e.candidate && e.candidate.candidate) found = true }
    pc.createDataChannel('probe')
    await pc.setLocalDescription(await pc.createOffer())
    const until = Date.now() + PROBE_WAIT_MS
    while (!found && Date.now() < until) await new Promise((r) => setTimeout(r, 100))
    return found
  } catch {
    return false
  } finally {
    try { pc?.close() } catch { /* already closed */ }
  }
}

function showBlockedNotice() {
  if (document.getElementById(NOTICE_ID)) return
  const box = document.createElement('div')
  box.id = NOTICE_ID
  box.setAttribute('role', 'alert')
  box.style.cssText = [
    'position:fixed', 'left:0', 'right:0', 'top:0', 'z-index:99000',
    'max-height:100%', 'overflow:auto', 'box-sizing:border-box',
    'padding:16px 18px', 'background:#3b2a00', 'color:#fff',
    'border-bottom:2px solid #f2a900', 'font:15px/1.45 system-ui,sans-serif',
  ].join(';')
  const add = (tag: string, text: string, css = '') => {
    const el = document.createElement(tag)
    el.textContent = text
    if (css) el.style.cssText = css
    box.appendChild(el)
    return el
  }
  add('div', 'This browser is blocking the page', 'font-weight:700;font-size:17px;margin-bottom:6px')
  add('div', 'The page gets everything it shows from the Sheen over WebRTC, and this browser '
    + 'will not let it connect that way. Until that changes the page stays empty. '
    + 'The Sheen itself is fine.', 'margin-bottom:10px')
  add('div', 'Vanadium (GrapheneOS): menu, Settings, Privacy and security, WebRTC IP handling '
    + 'policy, choose Default. Then reload this page.', 'margin-bottom:6px')
  add('div', 'Other browsers: allow WebRTC for this address (a privacy setting or an '
    + 'extension usually switches it off), or open the page in another browser.',
    'margin-bottom:12px')
  const row = document.createElement('div')
  row.style.cssText = 'display:flex;gap:10px'
  const button = (label: string, fn: () => void) => {
    const b = document.createElement('button')
    b.type = 'button'
    b.textContent = label
    b.style.cssText = 'padding:8px 14px;border:1px solid #f2a900;border-radius:6px;'
      + 'background:transparent;color:#fff;font:inherit;cursor:pointer'
    b.addEventListener('click', fn)
    row.appendChild(b)
  }
  button('Reload', () => window.location.reload())
  button('Hide', () => box.remove())
  box.appendChild(row)
  document.body.appendChild(box)
}

export function registerNewsheenPuck() {
  if (typeof document === 'undefined' || document.getElementById(STYLE_ID)) return

  window.setTimeout(() => {
    void browserOffersCandidates().then((ok) => { if (!ok) showBlockedNotice() })
  }, PROBE_AFTER_MS)

  const style = document.createElement('style')
  style.id = STYLE_ID
  /* !important because the window's own height is an inline style. */
  style.textContent = `.fw.fw--compact { height: calc(100% - var(${VAR}, 0px)) !important; }`
  document.head.appendChild(style)

  let last = -1
  const measure = () => {
    const dock = document.querySelector<HTMLElement>('.dock-wrap--phone')
    const h = dock ? dock.offsetHeight : 0
    if (h === last) return
    last = h
    document.documentElement.style.setProperty(VAR, `${h}px`)
  }

  /* The dock mounts after this runs, and comes and goes as the page flips
   * between the phone and the desktop layout. Reading one element's height
   * twice a second is cheaper than watching the whole page for it. */
  window.addEventListener('resize', measure)
  window.setInterval(measure, 500)
  measure()
}
