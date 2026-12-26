/**
 * ANSI escape handling for sketch log lines.
 *
 * Only SGR (colour and style) sequences are interpreted. Every other escape
 * sequence is dropped, and the text itself is always rendered by React as a
 * text node, so sketch output can never inject markup.
 */

export interface AnsiSpan {
  text: string;
  fg?: string;
  bg?: string;
  bold?: boolean;
  dim?: boolean;
  italic?: boolean;
  underline?: boolean;
}

const ESC = '\u001b';
const BEL = '\u0007';

// CSI (ESC [ params final), OSC (ESC ] ... BEL or ESC \), then every other
// escape: optional intermediate bytes and one final byte, as in ESC ( B.
const ESCAPE_RE = new RegExp(
  `${ESC}(?:\\[([0-?]*)[ -/]*([@-~])|\\][^${BEL}${ESC}]*(?:${BEL}|${ESC}\\\\)?|[ -/]*[0-~])`,
  'g',
);

const BASE_COLORS = [
  '#3b4252',
  '#f87171',
  '#4ade80',
  '#facc15',
  '#60a5fa',
  '#e879f9',
  '#22d3ee',
  '#d8dee9',
];

const BRIGHT_COLORS = [
  '#6b7280',
  '#fca5a5',
  '#86efac',
  '#fde047',
  '#93c5fd',
  '#f0abfc',
  '#67e8f9',
  '#ffffff',
];

const CUBE_STEPS = [0, 95, 135, 175, 215, 255];

function clampByte(value: number): number {
  return Number.isFinite(value) ? Math.max(0, Math.min(255, Math.trunc(value))) : 0;
}

function xterm256(index: number): string | undefined {
  if (!Number.isInteger(index) || index < 0 || index > 255) {
    return undefined;
  }
  if (index < 8) {
    return BASE_COLORS[index];
  }
  if (index < 16) {
    return BRIGHT_COLORS[index - 8];
  }
  if (index < 232) {
    const n = index - 16;
    const r = CUBE_STEPS[Math.floor(n / 36)];
    const g = CUBE_STEPS[Math.floor(n / 6) % 6];
    const b = CUBE_STEPS[n % 6];
    return `rgb(${r}, ${g}, ${b})`;
  }
  const gray = 8 + (index - 232) * 10;
  return `rgb(${gray}, ${gray}, ${gray})`;
}

type Style = Omit<AnsiSpan, 'text'>;

/** Reads an extended colour (`5;n` or `2;r;g;b`) that follows code 38 or 48. */
function readExtendedColor(codes: number[], at: number): { color: string | undefined; consumed: number } {
  const kind = codes[at];
  if (kind === 5) {
    return { color: xterm256(codes[at + 1] ?? -1), consumed: 2 };
  }
  if (kind === 2) {
    const r = clampByte(codes[at + 1] ?? 0);
    const g = clampByte(codes[at + 2] ?? 0);
    const b = clampByte(codes[at + 3] ?? 0);
    return { color: `rgb(${r}, ${g}, ${b})`, consumed: 4 };
  }
  return { color: undefined, consumed: codes.length };
}

function applySgr(style: Style, params: string): Style {
  const codes = params === '' ? [0] : params.split(/[;:]/).map((part) => (part === '' ? 0 : Number(part)));
  let next: Style = { ...style };
  for (let i = 0; i < codes.length; i += 1) {
    const code = codes[i];
    if (code === 0) {
      next = {};
    } else if (code === 1) {
      next.bold = true;
    } else if (code === 2) {
      next.dim = true;
    } else if (code === 3) {
      next.italic = true;
    } else if (code === 4) {
      next.underline = true;
    } else if (code === 22) {
      delete next.bold;
      delete next.dim;
    } else if (code === 23) {
      delete next.italic;
    } else if (code === 24) {
      delete next.underline;
    } else if (code >= 30 && code <= 37) {
      next.fg = BASE_COLORS[code - 30];
    } else if (code === 39) {
      delete next.fg;
    } else if (code >= 40 && code <= 47) {
      next.bg = BASE_COLORS[code - 40];
    } else if (code === 49) {
      delete next.bg;
    } else if (code >= 90 && code <= 97) {
      next.fg = BRIGHT_COLORS[code - 90];
    } else if (code >= 100 && code <= 107) {
      next.bg = BRIGHT_COLORS[code - 100];
    } else if (code === 38 || code === 48) {
      const { color, consumed } = readExtendedColor(codes, i + 1);
      if (color) {
        if (code === 38) {
          next.fg = color;
        } else {
          next.bg = color;
        }
      }
      i += consumed;
    }
  }
  return next;
}

export function hasAnsi(text: string): boolean {
  return text.includes(ESC);
}

/** The text with every escape sequence removed. */
export function stripAnsi(text: string): string {
  return hasAnsi(text) ? text.replace(ESCAPE_RE, '') : text;
}

/** Splits one log line into styled spans. Style does not carry across lines. */
export function parseAnsi(text: string): AnsiSpan[] {
  if (!hasAnsi(text)) {
    return [{ text }];
  }
  const spans: AnsiSpan[] = [];
  let style: Style = {};
  let cursor = 0;
  ESCAPE_RE.lastIndex = 0;
  for (let match = ESCAPE_RE.exec(text); match !== null; match = ESCAPE_RE.exec(text)) {
    if (match.index > cursor) {
      spans.push({ ...style, text: text.slice(cursor, match.index) });
    }
    if (match[2] === 'm') {
      style = applySgr(style, match[1] ?? '');
    }
    cursor = match.index + match[0].length;
  }
  if (cursor < text.length) {
    spans.push({ ...style, text: text.slice(cursor) });
  }
  return spans;
}
