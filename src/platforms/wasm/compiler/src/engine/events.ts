/**
 * Strict TypeScript event bus exposed globally as `window.fastLEDEvents`
 * (consumed by internal modules and FastLED/cli's --test harness).
 */

export type EventCallback<T = unknown> = (detail: T) => void;

export class FastLEDEventSystem extends EventTarget {
  private readonly startTime = Date.now();

  emit<T = Record<string, unknown>>(eventName: string, detail?: T): void {
    this.dispatchEvent(
      new CustomEvent(eventName, {
        detail: detail !== undefined ? { ...(detail as Record<string, unknown>), timestamp: Date.now() } : { timestamp: Date.now() },
      }),
    );
  }

  on<T = unknown>(eventName: string, callback: EventCallback<T>): () => void {
    const listener = (event: Event) => {
      const custom = event as CustomEvent<T>;
      callback(custom.detail);
    };
    this.addEventListener(eventName, listener);
    return () => this.removeEventListener(eventName, listener);
  }

  getUptimeMs(): number {
    return Date.now() - this.startTime;
  }
}

export const fastLEDEvents = new FastLEDEventSystem();

if (typeof window !== 'undefined') {
  (window as unknown as Record<string, unknown>).fastLEDEvents = fastLEDEvents;
}
