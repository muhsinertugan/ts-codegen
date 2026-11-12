// Test-only fixture (not a model): every construct the bridging emitter has a
// separate branch for, so the RN compile check in cpp/tests/CMakeLists.txt
// covers what the real models in ts/src/models happen not to use.

export enum Mixed {
  Zero,
  Five = 5,
  Six,
  Dee = "d",
}

export enum Ratio {
  Half = 0.5,
  Minus = -1,
}

export interface Empty {}

export interface Leaf {
  label: string;
  ok?: boolean;
}

export interface EdgeCases {
  mixed: Mixed;
  maybeMixed?: Mixed;
  ratios: Ratio[];
  empty: Empty;
  leaf?: Leaf;
  leaves: Leaf[];
  byNumber: Record<number, string>;
  maybeByNumber?: Record<number, Leaf>;
  byMixed: Record<Mixed, boolean>;
  byString?: Record<string, Leaf>;
}

// union members whose names are Swift keywords once lowercased (true/false)
export type Toggle = { enabled: true; level: number } | { enabled: false };
export interface Settings {
  toggle: Toggle;
}
