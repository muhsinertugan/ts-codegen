// Test fixture (not a model): the breadth of TypeScript the generator maps to
// C++. Generated and compiled against React Native's bridging headers by the
// bridging_check targets, and round-tripped through JSON by test_features.cpp.
import { Money } from "./shared-money";
import type { Currency as Cur } from "./shared-money";
import * as Ids from "./shared-ids";

// --- literal types -> enum class -------------------------------------------
export type Status = "draft" | "published" | "archived";
export type Priority = 1 | 2 | 3;
export const ROLES = ["admin", "editor", "viewer"] as const;
export type Role = (typeof ROLES)[number];
export const Colors = { Red: "red", Green: "green" } as const;
export type Color = (typeof Colors)[keyof typeof Colors];
export type ColorName = keyof typeof Colors;
export type Size = `${"s" | "m"}-${"wide" | "narrow"}`;
export type Visible = Exclude<Status, "archived">;
export type Loud = Uppercase<Status>;

// --- enums -------------------------------------------------------------------
export enum Flags {
  None = 0,
  Read = 1 << 0,
  Write = 1 << 1,
  ReadWrite = Read | Write,
}
export const enum Direction {
  Up = "UP",
  Down = "DOWN",
}

// --- aliases -----------------------------------------------------------------
export type ID = string;
export type Tags = readonly string[];
export type Matrix = number[][];
export type Point = [x: number, y: number];
export type Lookup = Record<string, number[]>;
export type CssLength = `${number}px`;
export type UserId = string & { readonly __brand: "UserId" };

// --- generics ----------------------------------------------------------------
export interface Page<T> {
  items: T[];
  total: number;
  next?: string | null;
}
export interface Pair<A, B = string> {
  first: A;
  second: B;
}
type Maybe<T> = T | null;
type Timestamped<T> = T & { at: number };

// --- interfaces, extends, utility types --------------------------------------
export interface Entity {
  id: ID;
  createdAt: number;
  readonly version: number;
}

export interface Article extends Entity {
  title: string;
  status: Status;
  priority: Priority;
  role: Role;
  color: Color;
  size: Size;
  author: { name: string; email?: string };
  tags: Tags;
  grid: Matrix;
  position: Point;
  scores: Lookup;
  statusCounts: Partial<Record<Status, number>>;
  counts: Record<Status, number>;
  meta: { [key: string]: string | number | boolean };
  extra: unknown;
  price: Money;
  currency: Cur;
  related: Ids.ArticleId[];
  flags: Flags;
  direction: Direction;
  note: string | null;
  summary: Maybe<string>;
  subtitle?: string;
  legacy: string | undefined;
  width: number | "auto";
  length: CssLength;
  "content-type": string;
  class: string;
}

export type ArticlePatch = Partial<Omit<Article, "id" | "createdAt">>;
export type ArticleSummary = Pick<Article, "id" | "title" | "status">;
export type ArticleKey = keyof ArticleSummary;
export type Title = Article["title"];
export type Stamped = Timestamped<{ text: string }>;
export type Flagged = { [K in "a" | "b"]?: boolean };
export type Strict = Required<{ a?: string; b?: number }>;

// --- unions ------------------------------------------------------------------
export type Shape =
  | { kind: "circle"; radius: number }
  | { kind: "rect"; width: number; height: number };

export interface Dot {
  type: 1;
  at: Point;
}
export interface Line {
  type: 2;
  from: Point;
  to: Point;
}
export type Mark = Dot | Line;

export type Value = string | number | boolean | string[] | Page<number>;

// --- recursion ---------------------------------------------------------------
export interface TreeNode {
  label: string;
  children: TreeNode[];
  parent?: TreeNode;
}

export interface Reply {
  body: string;
  replyTo: Reply | null;
}

// --- everything together -----------------------------------------------------
export interface Feed {
  page: Page<Article>;
  pairs: Pair<number>[];
  summaries: Page<ArticleSummary>;
  shapes: Shape[];
  marks: Mark[];
  values: Value[];
  current: Shape | null;
  tree: TreeNode;
  thread: Reply;
  owner: UserId;
  stamped: Stamped;
  patch: ArticlePatch;
  flagged: Flagged;
  strict: Strict;
  visible: Visible[];
  loud: Loud;
  colorNames: ColorName[];
  keys: ArticleKey[];
  title: Title;
}

// Tuples with optional and rest elements: [A, B?] may end early (a missing or
// null element is empty), [A, ...B[]] continues with any number of B.
export interface Spans {
  short: [string, number?];
  long: [label: string, ...values: number[]];
  both: [string, boolean?, ...number[]];
}

// Key remapping: renamed keys keep the value and `?` of the original key.
export type SpanGetters = { [K in keyof Spans as `get${Capitalize<string & K>}`]?: Spans[K] };

// Integer brands: whole numbers, checked on the wire (1.5 or 2^40 is an error).
export type Int32 = number & { readonly __brand: "int32" };
export type Int64 = number & { readonly __brand: "int64" };

export interface Counters {
  count: Int32;
  total: Int64;
  history: Int32[];
  limit?: Int32;
}
