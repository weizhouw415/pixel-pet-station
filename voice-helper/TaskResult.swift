import AppKit
import Foundation
let app=NSApplication.shared
app.setActivationPolicy(.accessory)
if CommandLine.arguments.count != 3 {exit(1)}
let title=CommandLine.arguments[1]
let url=URL(fileURLWithPath:CommandLine.arguments[2])
let content=(try? String(contentsOf:url,encoding:.utf8)) ?? "无法读取任务结果。"
DispatchQueue.main.async {
 NSApp.activate(ignoringOtherApps:true)
 let alert=NSAlert();alert.messageText=title;alert.informativeText="以下为任务结果，完整记录保存在本机。";alert.addButton(withTitle:"关闭")
 let scroll=NSScrollView(frame:NSRect(x:0,y:0,width:520,height:300));scroll.hasVerticalScroller=true
 let view=NSTextView(frame:NSRect(x:0,y:0,width:520,height:300));view.isEditable=false;view.string=String(content.prefix(20000));view.font=NSFont.systemFont(ofSize:14);scroll.documentView=view;alert.accessoryView=scroll
 _=alert.runModal();app.terminate(nil)
}
app.run()
