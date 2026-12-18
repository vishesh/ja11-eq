ObjC.import('AppKit');

function run([iconPath, executablePath]) {
    const image = $.NSImage.alloc.initWithContentsOfFile(iconPath);
    if (!image || !$.NSWorkspace.sharedWorkspace.setIconForFileOptions(image, executablePath, 0))
        throw new Error("Could not set the executable’s Finder icon.");
}
