package
{
    import flash.display.Graphics;
    import flash.display.MovieClip;
    import flash.text.TextField;
    import flash.text.TextFormat;

    public final class FitStyle
    {
        public static const TITLE_SIZE:Number = CONFIG::largeText ? 40 : 34;
        public static const BODY_SIZE:Number = CONFIG::largeText ? 26 : 21;
        public static const SMALL_SIZE:Number = CONFIG::largeText ? 20 : 16;
        public static const DETAIL_TITLE_SIZE:Number = CONFIG::largeText ? 32 : 27;
        public static const ink:uint = 0x08151C;
        public static const text:uint = 0xF1F2EC;
        public static const muted:uint = 0xAABCC6;
        public static const selectionFill:uint = text;
        public static const selectionText:uint = ink;
        public static const row:uint = 0x24363F;
        public static const panel:uint = 0x0E1B23;
        public static const line:uint = 0x52646D;
        public static const accent:uint = 0xDE9D65;

        public static function field(text:String, x:Number, y:Number, width:Number, height:Number,
                                     size:Number, color:uint):TextField
        {
            // Keep the DefineEditText font binding authored by build-fit-menu.
            var symbol:MovieClip = new FitBodyField();
            var result:TextField = symbol.getChildAt(0) as TextField;
            symbol.removeChild(result);
            var format:TextFormat = new TextFormat(); format.size = size; format.color = color;
            result.defaultTextFormat = format;
            result.textColor = color; setText(result, text);
            result.x = x; result.y = y; result.width = width; result.height = height;
            result.selectable = false; result.mouseEnabled = false; return result;
        }
        public static function setText(field:TextField, text:String):void
        {
            // Apply the requested format to authored text as well as future
            // text; relying on defaultTextFormat left in-game labels unformatted.
            var format:TextFormat = field.defaultTextFormat; format.color = field.textColor;
            field.text = text; field.defaultTextFormat = format; field.setTextFormat(format);
        }
        public static function align(field:TextField, alignment:String):void
        {
            var format:TextFormat = field.defaultTextFormat; format.align = alignment;
            field.defaultTextFormat = format; field.setTextFormat(format);
        }
        public static function centerLabel(field:TextField, height:Number):void
        {
            // The text starts two pixels inside a Scaleform text field.
            field.y = Math.round((height - field.textHeight) / 2) - 2;
        }
        private static function fits(field:TextField, maxHeight:Number):Boolean
        {
            return maxHeight ? field.textHeight <= maxHeight : field.textWidth <= field.width - 6;
        }
        // Fit a single line by width, or wrapped text by the supplied height.
        public static function fit(field:TextField, text:String, maxHeight:Number = 0):void
        {
            setText(field, text);
            if (!text.length || fits(field, maxHeight)) return;
            // setText has stored the colored default format; one copy serves every candidate.
            var format:TextFormat = field.defaultTextFormat;
            var low:int = 0, high:int = text.length - 1;
            var result:String = "...";
            while (low <= high) {
                var middle:int = (low + high) >>> 1;
                var end:int = middle;
                if (end && text.charCodeAt(end - 1) >= 0xD800 && text.charCodeAt(end - 1) <= 0xDBFF) --end;
                var candidate:String = text.substr(0, end) + "...";
                field.text = candidate; field.setTextFormat(format);
                if (fits(field, maxHeight)) { result = candidate; low = middle + 1; }
                else high = middle - 1;
            }
            field.text = result; field.setTextFormat(format);
        }
        public static function diamond(graphics:Graphics, x:Number, y:Number, color:uint):void
        {
            graphics.beginFill(color);
            graphics.moveTo(x, y - 7); graphics.lineTo(x + 7, y);
            graphics.lineTo(x, y + 7); graphics.lineTo(x - 7, y); graphics.lineTo(x, y - 7);
            graphics.endFill();
        }
    }
}
