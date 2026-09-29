// Gold-Standard model #2: API Response.
// Exercises: enum status, array of nested structs, optional error, metadata.

export enum ResponseStatus {
  Ok = "ok",
  Error = "error",
}

export interface ApiError {
  code: number;
  message: string;
}

export interface ApiItem {
  id: string;
  score: number;
  pinned: boolean;
}

export interface ApiResponse {
  status: ResponseStatus;
  requestId: string;
  items: ApiItem[];
  total: number;
  elapsedMs: number;
  error?: ApiError; // optional nested struct
}
