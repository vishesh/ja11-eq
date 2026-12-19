#import <AppKit/AppKit.h>
#include "app_icon.hpp"
#include "native_ui.hpp"
#include <wx/window.h>

wxBitmapBundle systemIcon(const char* symbol, const wxArtID& fallback, int size) {
    if (@available(macOS 11.0, *)) {
        NSImage* image = [NSImage imageWithSystemSymbolName:[NSString stringWithUTF8String:symbol]
                                   accessibilityDescription:nil];
        if (image) {
            auto config = [NSImageSymbolConfiguration configurationWithPointSize:size
                                                                          weight:NSFontWeightRegular];
            return wxBitmapBundle::FromBitmap(wxBitmap([image imageWithSymbolConfiguration:config]));
        }
    }
    return wxArtProvider::GetBitmapBundle(fallback, wxART_TOOLBAR, {size, size});
}

static NSTableView* tableView(NSView* view) {
    if ([view isKindOfClass:[NSTableView class]]) return (NSTableView*)view;
    for (NSView* child in view.subviews)
        if (NSTableView* table = tableView(child)) return table;
    return nil;
}

void stylePresetList(wxWindow& list) {
    NSTableView* table = tableView(list.GetHandle());
    if (@available(macOS 11.0, *)) {
        table.style = NSTableViewStyleInset;
    }
    table.rowHeight = 34;
    table.usesAlternatingRowBackgroundColors = NO;
    table.backgroundColor = NSColor.clearColor;
    table.enclosingScrollView.drawsBackground = NO;
}

void setApplicationIcon() {
    NSURL* iconURL = [NSBundle.mainBundle URLForResource:@"ja11-eq" withExtension:@"icns"];
    NSImage* image = iconURL ? [[NSImage alloc] initWithContentsOfURL:iconURL] : nil;
    if (!image) {
        NSData* png = [NSData dataWithBytes:ja11::appIconPng length:sizeof(ja11::appIconPng)];
        image = [[NSImage alloc] initWithData:png];
    }
    if (image) NSApp.applicationIconImage = image;
    [image release];
}

