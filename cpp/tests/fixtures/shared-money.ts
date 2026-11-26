// Test fixture: imported by ts-features.ts (cross-file references).
export enum Currency {
  USD = "usd",
  EUR = "eur",
}

export interface Money {
  amount: number;
  currency: Currency;
}
