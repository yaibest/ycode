// Pairing by the QR code the computer shows (Settings › Devices and remote › Share code there): the camera reads a
// "ycode://pair/..." or "ycode://platform/..." link and hands it to the library, as pasting it would.
import SwiftUI
import AVFoundation
import UIKit

struct ScanSheet: View {
    @Environment(\.dismiss) private var dismiss
    var body: some View {
        NavigationStack {
            Group {
                if AVCaptureDevice.default(for: .video) == nil {
                    Text(L("mobile-scan-no-camera")).foregroundStyle(Theme.dim).padding()
                } else {
                    ZStack(alignment: .bottom) {
                        QRScanner { code in
                            guard code.hasPrefix("ycode://") else { return false }
                            if code.hasPrefix("ycode://platform/") { Client.shared.cmd(["op": "platform_add", "config": code]) }
                            else { Client.shared.cmd(["op": "pair", "link": code]) }
                            dismiss()
                            return true
                        }
                        .ignoresSafeArea()
                        Text(L("mobile-scan-hint")).font(.footnote).padding(10).background(.ultraThinMaterial, in: Capsule()).padding(30)
                    }
                }
            }
            .navigationTitle(L("mobile-pair-scan")).navigationBarTitleDisplayMode(.inline)
            .toolbar { ToolbarItem(placement: .cancellationAction) { Button(L("mobile-cancel")) { dismiss() } } }
        }
    }
}

/// AVFoundation's metadata output on the back camera, QR codes only; found(code) true: done, the session stops.
struct QRScanner: UIViewControllerRepresentable {
    let found: (String) -> Bool
    func makeUIViewController(context: Context) -> ScannerController { ScannerController(found: found) }
    func updateUIViewController(_ c: ScannerController, context: Context) {}

    final class ScannerController: UIViewController, AVCaptureMetadataOutputObjectsDelegate {
        let found: (String) -> Bool
        private let session = AVCaptureSession()
        private var preview: AVCaptureVideoPreviewLayer?
        init(found: @escaping (String) -> Bool) { self.found = found; super.init(nibName: nil, bundle: nil) }
        required init?(coder: NSCoder) { nil }

        override func viewDidLoad() {
            super.viewDidLoad()
            guard let cam = AVCaptureDevice.default(for: .video), let input = try? AVCaptureDeviceInput(device: cam),
                  session.canAddInput(input) else { return }
            session.addInput(input)
            let out = AVCaptureMetadataOutput()
            guard session.canAddOutput(out) else { return }
            session.addOutput(out)
            out.setMetadataObjectsDelegate(self, queue: .main)
            out.metadataObjectTypes = [.qr]
            let p = AVCaptureVideoPreviewLayer(session: session)
            p.videoGravity = .resizeAspectFill
            view.layer.addSublayer(p)
            preview = p
            DispatchQueue.global(qos: .userInitiated).async { [session] in session.startRunning() }
        }
        override func viewDidLayoutSubviews() { super.viewDidLayoutSubviews(); preview?.frame = view.bounds }
        override func viewWillDisappear(_ animated: Bool) { super.viewWillDisappear(animated); session.stopRunning() }

        func metadataOutput(_ output: AVCaptureMetadataOutput, didOutput objects: [AVMetadataObject], from connection: AVCaptureConnection) {
            for o in objects {
                guard let s = (o as? AVMetadataMachineReadableCodeObject)?.stringValue else { continue }
                if found(s) { session.stopRunning(); return }
            }
        }
    }
}

/// About: the version and the open source licenses (Resources/THIRD-PARTY-LICENSES.txt, tools/gen-third-party-licenses.py).
struct LicensesView: View {
    var body: some View {
        let text = Bundle.main.url(forResource: "THIRD-PARTY-LICENSES", withExtension: "txt").flatMap { try? String(contentsOf: $0, encoding: .utf8) } ?? ""
        ScrollView {
            // (in pieces: one Text of 2000 lines is slow to lay out)
            LazyVStack(alignment: .leading, spacing: 0) {
                ForEach(Array(text.components(separatedBy: "\n").enumerated()), id: \.offset) { _, l in
                    Text(l.isEmpty ? " " : l).font(.system(size: 11, design: .monospaced)).foregroundStyle(Theme.ink)
                }
            }
            .padding(12)
        }
        .background(Theme.bg)
        .navigationTitle(L("mobile-licenses")).navigationBarTitleDisplayMode(.inline)
    }
}
