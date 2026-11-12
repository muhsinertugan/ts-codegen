// Swift parity test: the generated Swift models decode / encode the shared
// payloads (cpp/tests/fixtures/payloads/cases.json) exactly like the C++ and
// Kotlin ones: round trips are lossless, unknown enum values survive as
// .unknown(raw), and bad payloads fail with the same field path.
import Foundation

let roundTrip: [String: (Any) throws -> Any] = [
    "Article": { try Article.fromJs($0, "Article").toJs() },
    "Feed": { try Feed.fromJs($0, "Feed").toJs() },
    "Catalog": { try Catalog.fromJs($0, "Catalog").toJs() },
    "Shape": { try Shape.fromJs($0, "Shape").toJs() },
    "ShapeCircle": { try ShapeCircle.fromJs($0, "ShapeCircle").toJs() },
    "Spans": { try Spans.fromJs($0, "Spans").toJs() },
    "Counters": { try Counters.fromJs($0, "Counters").toJs() },
]

var failures = 0
func check(_ ok: Bool, _ name: String, _ detail: @autoclosure () -> String = "") {
    print("\(ok ? "PASS" : "FAIL") \(name)\(ok ? "" : ": " + detail())")
    if !ok { failures += 1 }
}

let data = try Data(contentsOf: URL(fileURLWithPath: CommandLine.arguments[1]))
let cases = try JSONSerialization.jsonObject(with: data) as! [[String: Any]]
for c in cases {
    let name = c["name"] as! String
    let value = c["value"]!
    guard let run = roundTrip[c["type"] as! String] else { check(false, name, "no round trip for \(c["type"]!)"); continue }
    do {
        let out = try run(value)
        if let expected = c["error"] as? String {
            check(false, name, "expected error '\(expected)', got a value")
        } else {
            let expected = c["roundTripAs"] ?? value
            check((out as AnyObject).isEqual(expected), name, "round trip differs: \(out)")
        }
    } catch let e as TsCodegenError {
        if let expected = c["error"] as? String {
            check(e.description.contains(expected), name, "got '\(e.description)', want '\(expected)'")
        } else {
            check(false, name, "unexpected error \(e.description)")
        }
    }
}

// typed values, not just round trips
let article = cases.first { $0["name"] as? String == "unknown enum value survives as Unknown(raw)" }!["value"]!
let a = try Article.fromJs(article, "Article")
check(a.status == .unknown("deleted"), "unknown string enum value is .unknown(raw)", "\(a.status)")
check(a.flags == .readWrite && a.width == .literal(.auto) && a.note == nil && a.legacy == nil,
      "enums, unions and optionals are typed", "\(a.flags) \(a.width)")
check(a.position.second == 20.5 && a.counts[.published] == 2, "tuples and enum-keyed records", "\(a.position)")
let feed = try Feed.fromJs(cases.first { $0["type"] as? String == "Feed" }!["value"]!, "Feed")
check(feed.tree.parent?.value.label == "p", "recursive member via Box", "\(String(describing: feed.tree.parent))")
check(feed.pairs.first?.second == "one", "generic default type argument (Pair<number>)")
if case .page(let p) = feed.values[4] {
    check(p.total == 1, "kind-dispatched union picks the generic struct")
} else {
    check(false, "kind-dispatched union picks the generic struct", "\(feed.values[4])")
}
check(feed == (try Feed.fromJs(feed.toJs(), "Feed")), "Equatable after a round trip")

print(failures == 0 ? "all Swift parity checks passed" : "\(failures) Swift parity check(s) failed")
exit(failures == 0 ? 0 : 1)
