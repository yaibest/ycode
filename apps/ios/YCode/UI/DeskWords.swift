// The words of yremote-kit's parts in this app (src/ui/lang/locales/*/mobile.ftl "mobile-desk-…").
import RemoteFiles
import RemoteScreen

/// Shorthand for the remote desktop's own words.
func D(_ id: String) -> String { L("mobile-desk-" + id) }

/// The keyboard's: its pages and the shortcuts, by YR_SC_*.
func deskBoard(mac: Bool) -> BoardWords {
    BoardWords(pages: ["board-typing", "board-shortcuts", "board-keys"].map(D), hide: D("board-hide"),
               shortcuts: ["copy", "paste", "cut", "undo", "redo", "all", "save", "find", "switch", "windows", "desktop", "tab-new", "close", "quit",
                           "full", "reload", "shot", mac ? "tasks-mac" : "tasks", mac ? "start-mac" : "start", "input"].map { D("sc-" + $0) })
}

/// The files' pages'.
func deskWord(_ w: FilesWord) -> String {
    switch w {
    case .ok: D("ok")
    case .cancel: L("mobile-cancel")
    case .done: L("mobile-done")
    case .retry: D("retry")
    case .filesNotGranted: D("files-not-granted")
    case .notGrantedD: D("not-granted-d")
    case .places: D("places")
    case .disks: D("disks")
    case .placeHome: D("place-home")
    case .placeDesktop: D("place-desktop")
    case .placeDocuments: D("place-documents")
    case .placeDownloads: D("place-downloads")
    case .room(let a): L("mobile-desk-room", ["room": a])
    case .folderEmpty: D("folder-empty")
    case .leftOut(let a): L("mobile-desk-left-out", ["n": a])
    case .hidden: D("hidden")
    case .reload: D("reload")
    case .select: D("select")
    case .selectN(let a): L("mobile-desk-select-n", ["n": a])
    case .newFolder: D("new-folder")
    case .rename: D("rename")
    case .name: D("name")
    case .trash: D("trash")
    case .trashAsk(let a): L("mobile-desk-trash-ask", ["n": a])
    case .trashFailed(let a, let b): L("mobile-desk-trash-failed", ["n": a, "why": b])
    case .download: D("download")
    case .upload: D("upload")
    case .uploadFiles: D("upload-files")
    case .uploadPhotos: D("upload-photos")
    case .transfers: D("transfers")
    case .transfersEmpty: D("transfers-empty")
    case .transfersClear: D("transfers-clear")
    case .transfersWhere: D("transfers-where")
    case .pause: D("pause")
    case .resume: D("resume")
    case .show: D("show")
    case .tkWaiting: D("tk-waiting")
    case .tkPaused: D("tk-paused")
    case .tkLocked: D("tk-locked")
    case .tkLost: D("tk-lost")
    case .tkDone: D("tk-done")
    case .tkStopped: D("tk-stopped")
    case .tkSomeFailed(let a): L("mobile-desk-tk-some-failed", ["n": a])
    case .tkFailed(let a): L("mobile-desk-tk-failed", ["why": a])
    case .tkAsk(let a): L("mobile-desk-tk-ask", ["n": a])
    case .tkOver: D("tk-over")
    case .tkBoth: D("tk-both")
    case .tkSkip: D("tk-skip")
    case .filesFull: D("files-full")
    case .fsNoent: D("fs-noent")
    case .fsDenied: D("fs-denied")
    case .fsExists: D("fs-exists")
    case .fsLink: D("fs-link")
    case .fsKind: D("fs-kind")
    case .fsName: D("fs-name")
    case .fsFull: D("fs-full")
    case .fsNotrash: D("fs-notrash")
    case .fsBusy: D("fs-busy")
    case .fsLocked: D("fs-locked")
    case .fsRefused: D("fs-refused")
    case .fsSlow: D("fs-slow")
    case .fsUnavailable: D("fs-unavailable")
    case .fsLost: D("fs-lost")
    case .fsIo: D("fs-io")
    case .twBad: D("tw-bad")
    case .twChanged: D("tw-changed")
    case .twMany: D("tw-many")
    }
}
