package
{
    public final class FitText
    {
        public static var japanese:Boolean;
        private static const en:Object = {
            "buttons.back": "BACK",
            "buttons.cancel": "CANCEL",
            "buttons.done": "DONE",
            "preview.loading": "Loading preview...",
            "preview.noThumbnail": "No preview",
            "preview.padCamera": "LB/RB to rotate    •    X/Y to zoom",
            "preview.padPages": "X/Y to turn pages    •    A to preview",
            "preview.pageControls": "Scroll to turn pages    •    Click to preview",
            "preview.panelUnavailable": "Can't preview this equipment.",
            "preview.playerControls": "Drag to rotate    •    Scroll to zoom",
            "preview.stickMove": "Move the ring with the right stick.",
            "fit.title": "Helmet Fit Editor",
            "fit.rebuild": "Rebuild helmet thumbnails"
        };
        private static const ja:Object = {
            "buttons.back": "戻る",
            "buttons.cancel": "キャンセル",
            "buttons.done": "完了",
            "preview.loading": "プレビューを読み込み中…",
            "preview.noThumbnail": "プレビューなし",
            "preview.padCamera": "LB/RB で回転    •    X/Y でズーム",
            "preview.padPages": "X/Y でページ切替    •    A でプレビュー",
            "preview.pageControls": "スクロールでページ切替    •    クリックでプレビュー",
            "preview.panelUnavailable": "この装備はプレビューできません。",
            "preview.playerControls": "ドラッグで回転    •    スクロールでズーム",
            "preview.stickMove": "右スティックでリングを移動",
            "fit.title": "ヘルメットの位置調整",
            "fit.rebuild": "ヘルメットのサムネイルを再生成"
        };
        public static function getLabel(key:String):String { return (japanese ? ja : en)[key]; }
    }
}
