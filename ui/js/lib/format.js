// Locale-aware formatting of numbers, units, dates and durations.
import { getLang, t } from './i18n.js';

const NBSP = ' ';
const cache = new Map();

function nf(minFrac, maxFrac) {
  const key = `${getLang()}|${minFrac}|${maxFrac}`;
  let f = cache.get(key);
  if (!f) {
    f = new Intl.NumberFormat(getLang(), { minimumFractionDigits: minFrac, maximumFractionDigits: maxFrac });
    cache.set(key, f);
  }
  return f;
}

function df(options) {
  const key = `d|${getLang()}|${JSON.stringify(options)}`;
  let f = cache.get(key);
  if (!f) {
    f = new Intl.DateTimeFormat(getLang(), options);
    cache.set(key, f);
  }
  return f;
}

const finite = (n) => typeof n === 'number' && Number.isFinite(n);

export function fmtNumber(n, digits = 0) {
  return finite(n) ? nf(digits, digits).format(n) : '–';
}

/** "4 ms", "0,4 ms" */
export function fmtMs(n, digits = 0) {
  return finite(n) ? `${nf(digits, digits).format(n)}${NBSP}ms` : '–';
}

/** "28,4 Mb/s" */
export function fmtMbps(n, digits = 1) {
  return finite(n) ? `${nf(digits, digits).format(n)}${NBSP}${t('unit.mbps')}` : '–';
}

/** kb/s value shown in Mb/s: 30000 -> "30 Mb/s" */
export function fmtKbpsAsMbps(kbps) {
  if (!finite(kbps)) return '–';
  const mb = kbps / 1000;
  return `${nf(0, mb % 1 === 0 ? 0 : 1).format(mb)}${NBSP}${t('unit.mbps')}`;
}

/** "0,0 %" (value already in percent) */
export function fmtPct(n, digits = 0) {
  if (!finite(n)) return '–';
  return `${nf(digits, digits).format(n)}${getLang() === 'fr' ? NBSP : ''}%`;
}

export function fmtFps(n) {
  return finite(n) ? `${nf(0, 0).format(n)}${NBSP}${t('unit.fps')}` : '–';
}

/** Link speed: "1 Gb/s", "866 Mb/s" */
export function fmtLink(mbps) {
  if (!finite(mbps) || mbps <= 0) return '–';
  if (mbps >= 1000) return `${nf(0, 1).format(mbps / 1000)}${NBSP}${t('unit.gbps')}`;
  return `${nf(0, 0).format(mbps)}${NBSP}${t('unit.mbps')}`;
}

export function fmtBytes(n) {
  if (!finite(n)) return '–';
  const units = [t('unit.b'), t('unit.kb'), t('unit.mb'), t('unit.gb')];
  let v = n;
  let i = 0;
  while (v >= 1000 && i < units.length - 1) {
    v /= 1000;
    i++;
  }
  return `${nf(0, i === 0 || v >= 100 ? 0 : 1).format(v)}${NBSP}${units[i]}`;
}

/** Session length: "1 h 42", "48 min", "35 s" */
export function fmtDuration(sec) {
  if (!finite(sec) || sec < 0) return '–';
  const s = Math.round(sec);
  if (s < 60) return `${s}${NBSP}s`;
  const m = Math.floor(s / 60);
  if (m < 60) return `${m}${NBSP}min`;
  const h = Math.floor(m / 60);
  const mm = String(m % 60).padStart(2, '0');
  return getLang() === 'fr' ? `${h}${NBSP}h${NBSP}${mm}` : `${h}${NBSP}h${NBSP}${mm}${NBSP}min`;
}

function dayDiff(ts) {
  const a = new Date(ts);
  const b = new Date();
  const da = new Date(a.getFullYear(), a.getMonth(), a.getDate()).getTime();
  const db = new Date(b.getFullYear(), b.getMonth(), b.getDate()).getTime();
  return Math.round((db - da) / 86400000);
}

export function fmtTime(ts) {
  return finite(ts) && ts > 0 ? df({ hour: '2-digit', minute: '2-digit' }).format(new Date(ts)) : '–';
}

export function fmtTimeSec(ts) {
  return finite(ts) && ts > 0 ? df({ hour: '2-digit', minute: '2-digit', second: '2-digit' }).format(new Date(ts)) : '–';
}

/** Day only: "aujourd'hui", "hier", "12 nov." */
export function fmtDay(ts, lower = false) {
  if (!finite(ts) || ts <= 0) return '–';
  const d = dayDiff(ts);
  let out;
  if (d === 0) out = t('date.today');
  else if (d === 1) out = t('date.yesterday');
  else {
    const sameYear = new Date(ts).getFullYear() === new Date().getFullYear();
    out = df(sameYear ? { day: 'numeric', month: 'short' } : { day: 'numeric', month: 'short', year: 'numeric' }).format(new Date(ts));
    return out;
  }
  return lower ? out.charAt(0).toLowerCase() + out.slice(1) : out;
}

/** In a sentence: "aujourd'hui à 9 h 05", "hier à 23 h 12", "dimanche à 18 h 40", "le 5 décembre". */
export function fmtWhen(ts) {
  if (!finite(ts) || ts <= 0) return '';
  const d = new Date(ts);
  const time = getLang() === 'fr' ? `${d.getHours()}${NBSP}h${NBSP}${String(d.getMinutes()).padStart(2, '0')}` : fmtTime(ts);
  const days = dayDiff(ts);
  if (days <= 0) return t('date.when.today', { time });
  if (days === 1) return t('date.when.yesterday', { time });
  if (days < 7) return t('date.when.week', { day: df({ weekday: 'long' }).format(d), time });
  const sameYear = d.getFullYear() === new Date().getFullYear();
  return t('date.when.date', { date: df(sameYear ? { day: 'numeric', month: 'long' } : { day: 'numeric', month: 'long', year: 'numeric' }).format(d) });
}

/** "15 décembre 2026" */
export function fmtDateLong(ts) {
  return finite(ts) && ts > 0 ? df({ day: 'numeric', month: 'long', year: 'numeric' }).format(new Date(ts)) : '';
}

/** "il y a 3 min", "à l'instant" */
export function fmtAgo(ts) {
  if (!finite(ts) || ts <= 0) return t('date.never');
  const sec = Math.max(0, Math.round((Date.now() - ts) / 1000));
  if (sec < 45) return t('date.justNow');
  const rtf = new Intl.RelativeTimeFormat(getLang(), { numeric: 'auto', style: 'short' });
  if (sec < 3600) return rtf.format(-Math.round(sec / 60), 'minute');
  if (sec < 86400) return rtf.format(-Math.round(sec / 3600), 'hour');
  if (sec < 86400 * 30) return rtf.format(-Math.round(sec / 86400), 'day');
  return fmtDay(ts);
}

/** Friendly name of an output height: "4K", "1440p", "1080p". */
export function fmtResName(height) {
  if (!finite(height) || height <= 0) return '–';
  if (height >= 2160) return '4K';
  return `${height}p`;
}
