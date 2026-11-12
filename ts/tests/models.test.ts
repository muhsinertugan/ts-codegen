import {
  AccountTier,
  AddressKind,
  ResponseStatus,
  PRIMITIVE_TO_CPP,
  SUPPORTED_PRIMITIVES,
  GOLD_STANDARD,
  ALL_SCHEMAS,
  fieldToCpp,
} from "../src/models";
import type { AppConfig, ApiResponse, UserProfile } from "../src/models";

describe("supported subset mapping", () => {
  it("maps each supported primitive to a C++ type", () => {
    for (const p of SUPPORTED_PRIMITIVES) {
      expect(PRIMITIVE_TO_CPP[p]).toBeDefined();
    }
    expect(PRIMITIVE_TO_CPP.number).toBe("double");
  });

  it("wraps array and optional fields into C++ containers", () => {
    expect(
      fieldToCpp({ name: "roles", tsType: "string", category: "array", optional: false, isArray: true }),
    ).toBe("std::vector<std::string>");
    expect(
      fieldToCpp({ name: "ttl", tsType: "number", category: "primitive", optional: true, isArray: false }),
    ).toBe("std::optional<double>");
  });

  it("maps Record<K, V> the same way the C++ emitter does", () => {
    const rec = (keyType: string, tsType: string, optional = false) =>
      fieldToCpp({ name: "m", tsType, category: "map", optional, isArray: false, keyType });
    expect(rec("string", "number")).toBe("std::unordered_map<std::string, double>");
    expect(rec("number", "string")).toBe("std::unordered_map<double, std::string>");
    expect(rec("StockZone", "number")).toBe("std::map<StockZone, double>");
    expect(rec("ShelfLevel", "number", true)).toBe("std::optional<std::map<ShelfLevel, double>>");
  });
});

describe("gold-standard schemas (the contract)", () => {
  it("covers the three required models", () => {
    expect(GOLD_STANDARD.map((m) => m.name)).toEqual([
      "UserProfile",
      "ApiResponse",
      "AppConfig",
    ]);
  });

  it("produces a valid C++ type for every field", () => {
    for (const model of GOLD_STANDARD) {
      for (const field of model.fields) {
        expect(fieldToCpp(field)).not.toMatch(/undefined/);
      }
    }
  });

  it("is closed: every enum/model reference has its own schema", () => {
    const known = new Set(ALL_SCHEMAS.map((m) => m.name));
    for (const model of ALL_SCHEMAS) {
      if (model.cppKind === "enum class") continue; // fields are members, not refs
      for (const field of model.fields) {
        const refs: string[] = [];
        if (field.category === "enum" || field.category === "model") refs.push(field.tsType);
        if (field.category === "map") refs.push(field.tsType, field.keyType ?? "");
        for (const ref of refs) {
          const isPrimitive = (SUPPORTED_PRIMITIVES as readonly string[]).includes(ref);
          expect(isPrimitive || known.has(ref)).toBe(true);
        }
      }
    }
  });
});

describe("gold-standard reference models compile", () => {
  it("constructs a UserProfile with nested array + optional", () => {
    const user: UserProfile = {
      id: "u1",
      displayName: "Muhsin",
      age: 30,
      verified: true,
      tier: AccountTier.Pro,
      roles: ["admin", "dev"],
      addresses: [
        { kind: AddressKind.Work, street: "1 Main", city: "Istanbul", postalCode: "34000", country: "TR" },
      ],
      createdAtEpoch: 1_700_000_000,
    };
    expect(user.addresses[0]?.country).toBe("TR");
    expect(user.email).toBeUndefined();
  });

  it("constructs an ApiResponse without optional error", () => {
    const res: ApiResponse = {
      status: ResponseStatus.Ok,
      requestId: "r1",
      items: [{ id: "a", score: 1.5, pinned: true }],
      total: 1,
      elapsedMs: 12,
    };
    expect(res.items[0]?.score).toBe(1.5);
    expect(res.error).toBeUndefined();
  });

  it("constructs an AppConfig", () => {
    const cfg: AppConfig = {
      appName: "Acme",
      buildNumber: 2026,
      defaultLocale: "tr-TR",
      flags: { darkMode: true, betaSearch: false },
      supportedLocales: ["tr-TR", "en-US"],
      telemetryEnabled: true,
    };
    expect(cfg.flags.darkMode).toBe(true);
  });
});
