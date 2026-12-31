// The words of yremote-kit's parts in this app (src/ui/lang/locales/*/mobile.ftl "mobile-desk-…").
package best.yai.ycode.ui

import best.yai.ycode.client.L
import best.yai.yremote.files.FilesWord
import best.yai.yremote.screen.BoardWords

/** Shorthand for the remote desktop's own words. */
fun D(id: String): String = L("mobile-desk-$id")

/** The keyboard's: its pages and the shortcuts, by YR_SC_*. */
fun deskBoard(mac: Boolean) = BoardWords(listOf("board-typing", "board-shortcuts", "board-keys").map(::D), D("board-hide"),
    listOf("copy", "paste", "cut", "undo", "redo", "all", "save", "find", "switch", "windows", "desktop", "tab-new", "close", "quit", "full", "reload", "shot",
        if (mac) "tasks-mac" else "tasks", if (mac) "start-mac" else "start", "input").map { D("sc-$it") })

/** The files' pages'. */
fun deskWord(w: FilesWord, a: Array<out Any>): String = when (w) {
    FilesWord.ROOM -> L(id(w), "room" to a[0])
    FilesWord.TK_FAILED -> L(id(w), "why" to a[0])
    FilesWord.TRASH_FAILED -> L(id(w), "n" to a[0], "why" to a[1])
    else -> if (a.isEmpty()) L(id(w)) else L(id(w), "n" to a[0])
}

private fun id(w: FilesWord) = when (w) {
    FilesWord.OK -> "mobile-desk-ok"
    FilesWord.CANCEL -> "mobile-cancel"
    FilesWord.DONE -> "mobile-done"
    FilesWord.RETRY -> "mobile-desk-retry"
    FilesWord.BACK -> "mobile-desk-back"
    FilesWord.MENU -> "mobile-desk-menu"
    FilesWord.FILES_NOT_GRANTED -> "mobile-desk-files-not-granted"
    FilesWord.NOT_GRANTED_D -> "mobile-desk-not-granted-d"
    FilesWord.PLACES -> "mobile-desk-places"
    FilesWord.DISKS -> "mobile-desk-disks"
    FilesWord.PLACE_HOME -> "mobile-desk-place-home"
    FilesWord.PLACE_DESKTOP -> "mobile-desk-place-desktop"
    FilesWord.PLACE_DOCUMENTS -> "mobile-desk-place-documents"
    FilesWord.PLACE_DOWNLOADS -> "mobile-desk-place-downloads"
    FilesWord.ROOM -> "mobile-desk-room"
    FilesWord.FOLDER_EMPTY -> "mobile-desk-folder-empty"
    FilesWord.LEFT_OUT -> "mobile-desk-left-out"
    FilesWord.HIDDEN -> "mobile-desk-hidden"
    FilesWord.RELOAD -> "mobile-desk-reload"
    FilesWord.SELECT -> "mobile-desk-select"
    FilesWord.SELECT_N -> "mobile-desk-select-n"
    FilesWord.NEW_FOLDER -> "mobile-desk-new-folder"
    FilesWord.RENAME -> "mobile-desk-rename"
    FilesWord.NAME -> "mobile-desk-name"
    FilesWord.TRASH -> "mobile-desk-trash"
    FilesWord.TRASH_ASK -> "mobile-desk-trash-ask"
    FilesWord.TRASH_FAILED -> "mobile-desk-trash-failed"
    FilesWord.DOWNLOAD -> "mobile-desk-download"
    FilesWord.UPLOAD -> "mobile-desk-upload"
    FilesWord.UPLOAD_FILES -> "mobile-desk-upload-files"
    FilesWord.UPLOAD_PHOTOS -> "mobile-desk-upload-photos"
    FilesWord.TRANSFERS -> "mobile-desk-transfers"
    FilesWord.TRANSFERS_EMPTY -> "mobile-desk-transfers-empty"
    FilesWord.TRANSFERS_CLEAR -> "mobile-desk-transfers-clear"
    FilesWord.TRANSFERS_WHERE -> "mobile-desk-transfers-where-android"
    FilesWord.PAUSE -> "mobile-desk-pause"
    FilesWord.RESUME -> "mobile-desk-resume"
    FilesWord.SHOW -> "mobile-desk-show"
    FilesWord.SHARE -> "mobile-desk-share"
    FilesWord.TK_WAITING -> "mobile-desk-tk-waiting"
    FilesWord.TK_PAUSED -> "mobile-desk-tk-paused"
    FilesWord.TK_LOCKED -> "mobile-desk-tk-locked"
    FilesWord.TK_LOST -> "mobile-desk-tk-lost"
    FilesWord.TK_DONE -> "mobile-desk-tk-done"
    FilesWord.TK_STOPPED -> "mobile-desk-tk-stopped"
    FilesWord.TK_SOME_FAILED -> "mobile-desk-tk-some-failed"
    FilesWord.TK_FAILED -> "mobile-desk-tk-failed"
    FilesWord.TK_ASK -> "mobile-desk-tk-ask"
    FilesWord.TK_OVER -> "mobile-desk-tk-over"
    FilesWord.TK_BOTH -> "mobile-desk-tk-both"
    FilesWord.TK_SKIP -> "mobile-desk-tk-skip"
    FilesWord.FILES_FULL -> "mobile-desk-files-full"
    FilesWord.FS_NOENT -> "mobile-desk-fs-noent"
    FilesWord.FS_DENIED -> "mobile-desk-fs-denied"
    FilesWord.FS_EXISTS -> "mobile-desk-fs-exists"
    FilesWord.FS_LINK -> "mobile-desk-fs-link"
    FilesWord.FS_KIND -> "mobile-desk-fs-kind"
    FilesWord.FS_NAME -> "mobile-desk-fs-name"
    FilesWord.FS_FULL -> "mobile-desk-fs-full"
    FilesWord.FS_NOTRASH -> "mobile-desk-fs-notrash"
    FilesWord.FS_BUSY -> "mobile-desk-fs-busy"
    FilesWord.FS_LOCKED -> "mobile-desk-fs-locked"
    FilesWord.FS_REFUSED -> "mobile-desk-fs-refused"
    FilesWord.FS_SLOW -> "mobile-desk-fs-slow"
    FilesWord.FS_UNAVAILABLE -> "mobile-desk-fs-unavailable"
    FilesWord.FS_LOST -> "mobile-desk-fs-lost"
    FilesWord.FS_IO -> "mobile-desk-fs-io"
    FilesWord.TW_BAD -> "mobile-desk-tw-bad"
    FilesWord.TW_CHANGED -> "mobile-desk-tw-changed"
    FilesWord.TW_MANY -> "mobile-desk-tw-many"
}
