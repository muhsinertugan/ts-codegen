// Gold-Standard model #1: User Profile.
// Exercises: string/numeric enums, optional, nested struct, array of structs.

export enum AccountTier {
  Free = "free",
  Pro = "pro",
  Enterprise = "enterprise",
}

export enum AddressKind {
  Home = "home",
  Work = "work",
  Billing = "billing",
}

export interface Address {
  kind: AddressKind;
  street: string;
  city: string;
  postalCode: string;
  country: string;
}

export interface UserProfile {
  id: string;
  displayName: string;
  age: number;
  verified: boolean;
  tier: AccountTier;
  roles: string[];
  addresses: Address[]; // array of nested structs
  email?: string; // optional primitive
  createdAtEpoch: number;
}
