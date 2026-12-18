// The secrets the C library keeps apart from its catalog file (include/ycode_client.h ycc_secret_*_fn): a computer's
// direct key, by name ("ycode.env.<id>"), as generic passwords of this app in the Keychain. This device only, readable
// after the first unlock (the library reads it when the app is woken in the background), never in a backup or iCloud:
// a phone restored elsewhere pairs again. Called on the library's thread; SecItem is safe there.
import Foundation
import Security
import YcodeClient

enum Keychain {
    private static let service = "best.yai.ycode.secrets"

    private static func query(_ name: String) -> [String: Any] {
        [kSecClass as String: kSecClassGenericPassword, kSecAttrService as String: service, kSecAttrAccount as String: name]
    }

    /// written (nil: removed); false when the Keychain said no
    static func put(_ name: String, _ value: String?) -> Bool {
        let q = query(name)
        guard let value else {
            let s = SecItemDelete(q as CFDictionary)
            return s == errSecSuccess || s == errSecItemNotFound
        }
        let data = Data(value.utf8)
        let attrs: [String: Any] = [kSecValueData as String: data,
                                    kSecAttrAccessible as String: kSecAttrAccessibleAfterFirstUnlockThisDeviceOnly]
        var s = SecItemUpdate(q as CFDictionary, attrs as CFDictionary)
        if s == errSecItemNotFound { s = SecItemAdd(q.merging(attrs) { $1 } as CFDictionary, nil) }
        return s == errSecSuccess
    }

    static func get(_ name: String) -> String? {
        var q = query(name)
        q[kSecReturnData as String] = true
        q[kSecMatchLimit as String] = kSecMatchLimitOne
        var out: CFTypeRef?
        guard SecItemCopyMatching(q as CFDictionary, &out) == errSecSuccess, let d = out as? Data else { return nil }
        return String(data: d, encoding: .utf8)
    }

    /// the library's two callbacks
    static let cPut: ycc_secret_put_fn = { _, name, value in
        guard let name else { return false }
        return Keychain.put(String(cString: name), value.map { String(cString: $0) })
    }
    static let cGet: ycc_secret_get_fn = { _, name, out, cap in
        guard let name, let out, cap > 0, let v = Keychain.get(String(cString: name)) else { return false }
        let bytes = Array(v.utf8)
        guard bytes.count < cap else { return false }
        bytes.withUnsafeBufferPointer { b in b.baseAddress.map { memcpy(out, $0, bytes.count) } }
        out[bytes.count] = 0
        return true
    }
}
