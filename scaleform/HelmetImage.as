package
{
    import flash.display.Bitmap;
    import flash.display.Loader;
    import flash.display.Sprite;
    import flash.events.Event;
    import flash.events.IOErrorEvent;
    import flash.events.SecurityErrorEvent;
    import flash.net.URLRequest;
    import flash.utils.getTimer;

    // Keep a decoded tile across hover changes. Failed DDS files fall back to a live model.
    public final class HelmetImage extends Sprite
    {
        private var loader:Loader;
        private var bitmap:Bitmap;
        private var source:String = "";
        private var command:int;
        private var started:int;
        private var side:Number;

        public function HelmetImage(parentClip:Sprite, left:Number, top:Number, size:Number)
        {
            mouseEnabled = mouseChildren = false;
            x = left; y = top; side = size;
            parentClip.addChild(this);
        }
        public function show(item:Object):void
        {
            var path:String = item && item.image ? String(item.image) : "";
            command = item ? item.command : 0;
            if (path == source) return;
            clear();
            source = path;
            if (!path) return;
            started = getTimer();
            loader = new Loader();
            loader.contentLoaderInfo.addEventListener(Event.COMPLETE, finish);
            loader.contentLoaderInfo.addEventListener(IOErrorEvent.IO_ERROR, finish);
            loader.contentLoaderInfo.addEventListener(SecurityErrorEvent.SECURITY_ERROR, finish);
            try { loader.load(new URLRequest("../" + path.split("\\").join("/"))); }
            catch (error:Error) { clear(); }
        }
        private function finish(event:Event):void
        {
            if (!loader || event.target != loader.contentLoaderInfo) return;
            if (event.type == Event.COMPLETE) bitmap = loader.content as Bitmap;
            if (!bitmap || !bitmap.bitmapData || bitmap.width <= 0 || bitmap.height <= 0) { clear(); return; }
            bitmap.smoothing = true;
            bitmap.scaleX = bitmap.scaleY = Math.min(side/bitmap.width, side/bitmap.height);
            bitmap.x = (side-bitmap.width)/2;
            bitmap.y = (side-bitmap.height)/2;
            addChild(bitmap);
        }
        private function clear():void
        {
            if (!loader) return;
            if (bitmap && bitmap.parent == this) removeChild(bitmap);
            bitmap = null;
            loader.contentLoaderInfo.removeEventListener(Event.COMPLETE, finish);
            loader.contentLoaderInfo.removeEventListener(IOErrorEvent.IO_ERROR, finish);
            loader.contentLoaderInfo.removeEventListener(SecurityErrorEvent.SECURITY_ERROR, finish);
            try { loader.close(); } catch (cancel:Error) {}
            try { loader.unload(); } catch (unload:Error) {}
            loader = null;
        }
        public function get failed():int
        {
            return source && !bitmap && (!loader || getTimer()-started > 3000) ? command : 0;
        }
    }
}
