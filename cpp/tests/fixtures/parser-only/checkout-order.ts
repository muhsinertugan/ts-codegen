// Parser-only fixture (cpp/tests/test_generator.cpp): validated by the parser,
// never generated or compiled, so it may reuse names like Currency that the
// generated fixtures one folder up also define.
// Complex test model: an e-commerce checkout order.
// Stress-tests the generator with: string + numeric enums, 3 levels of nested
// structs, arrays of nested structs, arrays of enums, optional structs, and an
// optional array (-> std::optional<std::vector<T>>).

export enum Currency {
  USD = "usd",
  EUR = "eur",
  TRY = "try",
}

export enum OrderStatus {
  Pending = "pending",
  Paid = "paid",
  Shipped = "shipped",
  Delivered = "delivered",
  Cancelled = "cancelled",
}

// Numeric enum — members map to enum class ordinals on the C++ side.
export enum FulfillmentPriority {
  Standard,
  Express,
  Overnight,
}

export enum DiscountKind {
  Percentage = "percentage",
  FixedAmount = "fixed_amount",
  FreeShipping = "free_shipping",
}

export interface Money {
  currency: Currency;
  amountMinor: number; // integer minor units (cents)
}

export interface GeoPoint {
  latitude: number;
  longitude: number;
}

export interface ShippingAddress {
  recipient: string;
  line1: string;
  line2?: string; // optional primitive
  city: string;
  postalCode: string;
  country: string;
  location?: GeoPoint; // optional nested struct (3rd level)
}

export interface Discount {
  kind: DiscountKind;
  code: string;
  amount: Money; // nested struct
  appliesTo?: string[]; // optional array of primitives
}

export interface OrderLine {
  sku: string;
  title: string;
  quantity: number;
  unitPrice: Money; // nested struct
  discounts: Discount[]; // array of nested structs (each with its own nesting)
  giftWrapped: boolean;
}

export interface Payment {
  provider: string;
  authorized: boolean;
  capturedAmount?: Money; // optional nested struct
}

export interface Order {
  id: string;
  status: OrderStatus; // enum ref
  priority: FulfillmentPriority; // numeric enum ref
  lines: OrderLine[]; // array of deeply-nested structs
  shipping: ShippingAddress; // nested struct
  billing?: ShippingAddress; // optional nested struct
  payments: Payment[];
  appliedDiscounts: Discount[];
  acceptedCurrencies: Currency[]; // array of enums -> std::vector<Currency>
  couponCodes: Array<string>; // Array<T> alias -> std::vector<std::string>
  metadata: Record<string, string>; // Record -> std::unordered_map<std::string, std::string>
  priceByCurrency: Record<Currency, Money>; // enum-keyed Record -> std::map<Currency, Money>
  tags?: string[]; // optional array -> std::optional<std::vector<std::string>>
  notes?: string;
  subtotal: Money;
  total: Money;
  createdAtEpoch: number;
}
