// The gold-standard models are plain TypeScript: these tests only check that
// realistic values typecheck against them. What they turn into in C++ is
// tested where it's generated (cpp/tests/test_generator.cpp, test_json.cpp).
import { AccountTier, AddressKind, ResponseStatus } from "../src/models";
import type { AppConfig, ApiResponse, UserProfile } from "../src/models";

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
