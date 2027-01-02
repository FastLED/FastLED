/**
 * Interactive CLI terminal, shown when the page is served by `FastLED/cli`.
 *
 * It keeps the `/terminal/ws` WebSocket PTY protocol and the `#terminal-*`
 * element ids that FastLED/cli's tests use.
 *
 * The terminal can sit in the utility drawer below the canvas or in a modal
 * dialog. Its toolbar, status line and shell are one element, rendered inside
 * the dialog and moved by hand into the drawer and back. Popping out or
 * docking therefore keeps the same xterm instance and the same connection:
 * the shell session is not even reattached. (A portal would need
 * `react-dom`, which FastLED/cli does not vendor.)
 */

import { useCallback, useEffect, useLayoutEffect, useRef, useState } from 'react';
import { terminalRunToken } from './terminalToken.ts';

interface XtermLike {
  cols: number;
  rows: number;
  open(container: HTMLElement): void;
  focus(): void;
  dispose(): void;
  write(data: Uint8Array | string, cb?: () => void): void;
  onData(cb: (data: string) => void): void;
  onBinary(cb: (data: string) => void): void;
  getSelection(): string;
  buffer: {
    active: {
      length: number;
      getLine(index: number): { translateToString(trimRight?: boolean): string } | undefined;
    };
  };
}

interface XtermFactoryResult {
  terminal: XtermLike;
  fit: () => void;
}

declare global {
  interface Window {
    __fastled_create_xterm?: () => XtermFactoryResult;
  }
}

const TOKEN_KEY = 'fastled.terminal.reattach';

function readToken(): string | null {
  try {
    return window.sessionStorage.getItem(TOKEN_KEY);
  } catch {
    return null;
  }
}

function storeToken(token: string | null): void {
  try {
    if (token === null) {
      window.sessionStorage.removeItem(TOKEN_KEY);
    } else {
      window.sessionStorage.setItem(TOKEN_KEY, token);
    }
  } catch {
    // Ignore restricted sessionStorage.
  }
}

function createFallbackTerminal(): XtermFactoryResult {
  let root: HTMLPreElement | null = null;
  let dataHandler: ((data: string) => void) | null = null;
  const decoder = new TextDecoder();
  let text = '';
  let cachedLines: string[] | null = null;

  const getLines = (): string[] => {
    if (cachedLines === null) {
      cachedLines = text.split('\n');
    }
    return cachedLines;
  };

  const SPECIAL_KEYS: Record<string, string> = {
    Enter: '\r',
    Backspace: '\x7f',
    Tab: '\t',
    Escape: '\x1b',
    ArrowUp: '\x1b[A',
    ArrowDown: '\x1b[B',
    ArrowRight: '\x1b[C',
    ArrowLeft: '\x1b[D',
    Home: '\x1b[H',
    End: '\x1b[F',
    Delete: '\x1b[3~',
  };

  const terminal: XtermLike = {
    cols: 100,
    rows: 28,
    open(container: HTMLElement) {
      container.textContent = '';
      const pre = document.createElement('pre');
      pre.tabIndex = 0;
      pre.style.margin = '0';
      pre.style.padding = '8px';
      pre.style.width = '100%';
      pre.style.height = '100%';
      pre.style.overflow = 'auto';
      pre.style.fontFamily = 'var(--fl-font-mono)';
      pre.style.fontSize = '13px';
      pre.style.outline = 'none';
      pre.addEventListener('keydown', (event) => {
        if (!dataHandler) return;
        const seq = event.key === 'Tab' && event.shiftKey ? '\x1b[Z' : SPECIAL_KEYS[event.key];
        if (seq !== undefined && !event.ctrlKey && !event.altKey && !event.metaKey) {
          event.preventDefault();
          dataHandler(seq);
        } else if (event.ctrlKey && event.key.length === 1) {
          const code = event.key.toUpperCase().charCodeAt(0) - 64;
          if (code >= 1 && code <= 26) {
            event.preventDefault();
            dataHandler(String.fromCharCode(code));
          }
        } else if (event.key.length === 1 && !event.altKey && !event.metaKey) {
          event.preventDefault();
          dataHandler(event.key);
        }
      });
      container.appendChild(pre);
      root = pre;
    },
    focus() {
      root?.focus();
    },
    dispose() {
      if (root) {
        root.remove();
        root = null;
      }
    },
    write(data: Uint8Array | string, cb?: () => void) {
      const chunk = typeof data === 'string' ? data : decoder.decode(data, { stream: true });
      text += chunk;
      if (text.length > 200_000) {
        text = text.slice(-160_000);
      }
      cachedLines = null;
      if (root) {
        root.textContent = text;
        root.scrollTop = root.scrollHeight;
      }
      cb?.();
    },
    onData(cb) {
      dataHandler = cb;
    },
    onBinary() {
      // Fallback terminal sends UTF-8 input.
    },
    getSelection() {
      return window.getSelection()?.toString() ?? '';
    },
    buffer: {
      active: {
        get length() {
          return getLines().length;
        },
        getLine(index: number) {
          const lines = getLines();
          return { translateToString: () => lines[index] ?? '' };
        },
      },
    },
  };

  return { terminal, fit: () => {} };
}

export type TerminalPlacement = 'dialog' | 'dock';

export interface TerminalDialogProps {
  open: boolean;
  onClose: () => void;
}

/** The terminal as a modal dialog only; FastLED/cli's own fixtures mount this. */
export function TerminalDialog({ open, onClose }: TerminalDialogProps) {
  return <TerminalView open={open} placement="dialog" dockHost={null} onClose={onClose} />;
}

export interface TerminalViewProps {
  /** Whether the terminal is on screen, wherever it is placed. */
  open: boolean;
  placement: TerminalPlacement;
  /** The drawer's terminal panel, while the drawer shows it. */
  dockHost: HTMLElement | null;
  onClose: () => void;
  /** Absent where there is no drawer to dock into. */
  onPlacementChange?: (placement: TerminalPlacement) => void;
}

export function TerminalView({ open, placement, dockHost, onClose, onPlacementChange }: TerminalViewProps) {
  const dialogRef = useRef<HTMLDialogElement | null>(null);
  // The one element that holds the terminal. React renders it inside the
  // dialog; while docked it is moved into the drawer by hand, which keeps
  // xterm's DOM and state. React only ever patches it in place.
  const panelRef = useRef<HTMLDivElement | null>(null);
  // A dialog closed in order to dock is not the user closing the terminal.
  const dockingRef = useRef(false);
  const containerRef = useRef<HTMLDivElement | null>(null);
  const copyRef = useRef<HTMLButtonElement | null>(null);
  const socketRef = useRef<WebSocket | null>(null);
  const termRef = useRef<XtermFactoryResult | null>(null);
  const queueRef = useRef<object[]>([]);
  const timerRef = useRef<ReturnType<typeof setTimeout> | null>(null);
  const [status, setStatus] = useState('');
  const [restartDisabled, setRestartDisabled] = useState(false);

  const sendMessage = useCallback((msg: object) => {
    const sock = socketRef.current;
    if (sock && sock.readyState === WebSocket.OPEN) {
      if (sock.bufferedAmount > 256 * 1024) {
        setStatus('Input queue full; reconnect to continue.');
        sock.close();
        return;
      }
      sock.send(JSON.stringify(msg));
    }
  }, []);

  const resize = useCallback(() => {
    const container = containerRef.current;
    const handle = termRef.current;
    // Fitting a terminal that is not laid out would shrink it to nothing.
    if (!handle || !container || !container.isConnected || container.clientWidth === 0) {
      return;
    }
    handle.fit();
    sendMessage({ type: 'resize', cols: handle.terminal.cols, rows: handle.terminal.rows });
  }, [sendMessage]);

  const drainInput = useCallback(() => {
    timerRef.current = null;
    const sock = socketRef.current;
    if (!sock || sock.readyState > WebSocket.OPEN) {
      queueRef.current = [];
      return;
    }
    if (sock.readyState === WebSocket.OPEN && queueRef.current.length > 0) {
      sendMessage(queueRef.current.shift()!);
    }
    if (queueRef.current.length > 0) {
      timerRef.current = setTimeout(drainInput, 4);
    }
  }, [sendMessage]);

  const enqueueInput = useCallback(
    (messages: object[]) => {
      if (queueRef.current.length + messages.length > 128) {
        setStatus('Paste exceeds the input queue limit; reconnect to continue.');
        socketRef.current?.close();
        return;
      }
      queueRef.current.push(...messages);
      if (timerRef.current === null) {
        drainInput();
      }
    },
    [drainInput],
  );

  const connect = useCallback(
    (reattach: string | null = readToken()) => {
      const container = containerRef.current;
      if (!container) {
        return;
      }
      socketRef.current?.close();
      if (timerRef.current !== null) {
        clearTimeout(timerRef.current);
        timerRef.current = null;
      }
      queueRef.current = [];
      termRef.current?.terminal.dispose();

      const handle =
        typeof window.__fastled_create_xterm === 'function'
          ? window.__fastled_create_xterm()
          : createFallbackTerminal();
      termRef.current = handle;
      handle.terminal.open(container);
      resize();
      handle.terminal.focus();

      const url = new URL('/terminal/ws', window.location.href);
      url.protocol = window.location.protocol === 'https:' ? 'wss:' : 'ws:';
      // A cli that issues a per-run token refuses the terminal without it;
      // a cli that issues none ignores the field.
      const runToken = terminalRunToken();
      if (runToken !== null) {
        url.searchParams.set('token', runToken);
      }
      if (reattach) {
        url.searchParams.set('reattach', reattach);
      }

      const connection = new WebSocket(url);
      socketRef.current = connection;
      connection.binaryType = 'arraybuffer';
      setStatus('Connecting…');
      setRestartDisabled(true);

      connection.onopen = () => {
        if (socketRef.current !== connection) return;
        setStatus('Connected — interactive shell');
        resize();
      };

      connection.onmessage = (event) => {
        if (socketRef.current !== connection) return;
        if (event.data instanceof ArrayBuffer) {
          handle.terminal.write(new Uint8Array(event.data), () => {
            if (socketRef.current === connection) {
              sendMessage({ type: 'ack' });
            }
          });
        } else {
          let message: { reattach?: string; exit?: number; error?: string };
          try {
            message = JSON.parse(String(event.data)) as {
              reattach?: string;
              exit?: number;
              error?: string;
            };
          } catch {
            return;
          }
          if (typeof message.reattach === 'string') {
            storeToken(message.reattach);
            return;
          }
          if (message.exit !== undefined) {
            storeToken(null);
          }
          setStatus(message.error || `Shell exited (${message.exit ?? '?'}).`);
        }
      };

      connection.onerror = () => {
        if (socketRef.current === connection) {
          setStatus('Terminal connection failed. To use the terminal, open the link that fastled printed.');
        }
      };

      connection.onclose = () => {
        if (socketRef.current !== connection) return;
        setRestartDisabled(false);
        setStatus((prev) =>
          prev.startsWith('Connected') || prev === 'Connecting…'
            ? 'Disconnected. Restart opens a new shell in the sketch directory.'
            : prev,
        );
      };

      handle.terminal.onData((data: string) => {
        const points = Array.from(data);
        const messages: object[] = [];
        for (let i = 0; i < points.length; i += 4096) {
          messages.push({ type: 'input', data: points.slice(i, i + 4096).join('') });
        }
        enqueueInput(messages);
      });

      handle.terminal.onBinary((data: string) => {
        const bytes = Array.from(data, (char) => char.charCodeAt(0) & 255);
        const messages: object[] = [];
        for (let i = 0; i < bytes.length; i += 4096) {
          messages.push({ type: 'binary', data: bytes.slice(i, i + 4096) });
        }
        enqueueInput(messages);
      });
    },
    [enqueueInput, resize, sendMessage],
  );

  // Before the effect below, so the terminal is laid out when it connects.
  useLayoutEffect(() => {
    const panel = panelRef.current;
    const host = placement === 'dock' ? dockHost : dialogRef.current;
    if (panel && host && panel.parentElement !== host) {
      host.appendChild(panel);
    }
  }, [placement, dockHost]);

  // React removes the panel from the dialog when this unmounts, so it has to
  // be there. A layout cleanup runs before React removes the elements.
  useLayoutEffect(() => {
    const dialog = dialogRef.current;
    const panel = panelRef.current;
    return () => {
      if (dialog && panel && panel.parentElement !== dialog) {
        dialog.appendChild(panel);
      }
    };
  }, []);

  useEffect(() => {
    const dlg = dialogRef.current;
    if (!dlg) return;
    const inDialog = open && placement === 'dialog';
    if (inDialog && !dlg.open) {
      dlg.showModal();
    } else if (!inDialog && dlg.open) {
      dockingRef.current = open;
      dlg.close();
    }
    // Docked, the drawer's panel arrives one render after `open`.
    if (open && (placement === 'dialog' || dockHost !== null)) {
      if (!termRef.current) {
        connect();
      }
      resize();
      termRef.current?.terminal.focus();
    }
  }, [open, placement, dockHost, connect, resize]);

  useEffect(() => {
    const container = containerRef.current;
    if (!container) return undefined;
    // Fitting changes the observed layout, so it waits for the next frame. Inside
    // the callback the browser reports an undelivered ResizeObserver notification.
    let frame = 0;
    const obs = new ResizeObserver(() => {
      window.cancelAnimationFrame(frame);
      frame = window.requestAnimationFrame(() => resize());
    });
    obs.observe(container);
    const onHide = () => socketRef.current?.close();
    window.addEventListener('pagehide', onHide);
    return () => {
      obs.disconnect();
      window.cancelAnimationFrame(frame);
      window.removeEventListener('pagehide', onHide);
    };
  }, [resize]);

  useEffect(() => {
    return () => {
      if (timerRef.current !== null) {
        window.clearTimeout(timerRef.current);
        timerRef.current = null;
      }
      socketRef.current?.close();
      socketRef.current = null;
      termRef.current?.terminal.dispose();
      termRef.current = null;
    };
  }, []);

  const handleCopy = async () => {
    const handle = termRef.current;
    if (!handle) return;
    const buffer = handle.terminal.buffer.active;
    const lines: string[] = [];
    for (let i = 0; i < buffer.length; i += 1) {
      lines.push(buffer.getLine(i)?.translateToString(true) || '');
    }
    try {
      await navigator.clipboard.writeText(handle.terminal.getSelection() || lines.join('\n'));
    } catch {
      setStatus('Clipboard unavailable; select text and use your system copy shortcut.');
    }
  };

  const close = () => {
    if (placement === 'dialog') {
      // Closing the dialog gives the focus back to the button that opened it.
      dialogRef.current?.close();
      onClose();
    } else {
      onClose();
      document.getElementById('terminal-open')?.focus();
    }
  };

  return (
    <dialog
      id="terminal-dialog"
      ref={dialogRef}
      aria-labelledby="terminal-title"
      onCancel={(event) => {
        // Escape belongs to shell applications (vim, agents), not dialog dismissal.
        event.preventDefault();
      }}
      onClose={() => {
        if (dockingRef.current) {
          dockingRef.current = false;
          return;
        }
        onClose();
        document.getElementById('terminal-open')?.focus();
      }}
    >
      <div
        ref={panelRef}
        className="terminal-panel"
        data-placement={placement}
        onKeyDownCapture={(event) => {
          // The shell owns Tab, Shift+Tab and Escape, so keyboard users need one
          // reserved chord to leave it. Capture runs before xterm sees the key.
          if (event.key === 'F6' && event.shiftKey && containerRef.current?.contains(event.target as Node)) {
            event.preventDefault();
            event.stopPropagation();
            copyRef.current?.focus();
          }
        }}
      >
        <div className="terminal-toolbar">
          <strong id="terminal-title">Terminal</strong>
          <span id="terminal-status" role="status" aria-live="polite">
            {status}
          </span>
          <button
            id="terminal-copy"
            ref={copyRef}
            type="button"
            className="fl-btn"
            onClick={() => void handleCopy()}
          >
            Copy
          </button>
          <button
            id="terminal-restart"
            type="button"
            className="fl-btn"
            disabled={restartDisabled}
            onClick={() => {
              storeToken(null);
              connect(null);
            }}
          >
            Restart
          </button>
          {onPlacementChange && (
            <button
              id="terminal-popout"
              type="button"
              className="fl-btn"
              title={
                placement === 'dock'
                  ? 'Move the terminal into a large dialog; the shell keeps running'
                  : 'Move the terminal back below the canvas; the shell keeps running'
              }
              onClick={() => onPlacementChange(placement === 'dock' ? 'dialog' : 'dock')}
            >
              {placement === 'dock' ? 'Pop Out' : 'Dock'}
            </button>
          )}
          <button id="terminal-close" type="button" className="fl-btn" onClick={close}>
            Close
          </button>
        </div>
        <span id="terminal-focus-hint">Press Shift+F6 to move from the shell to these buttons.</span>
        <div
          id="terminal-container"
          ref={containerRef}
          role="group"
          aria-label="Interactive shell"
          aria-describedby="terminal-focus-hint"
        />
      </div>
    </dialog>
  );
}
