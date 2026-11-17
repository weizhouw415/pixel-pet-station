import Foundation
import AppKit
let app=NSApplication.shared
app.setActivationPolicy(.accessory)
func reply(_ status:String,_ text:String?=nil) {
 var result:[String:String] = ["status":status];if let value=text {result["text"]=value}
 if let data=try? JSONSerialization.data(withJSONObject:result),let line=String(data:data,encoding:.utf8) {print(line);fflush(stdout)}
 app.terminate(nil)
}
guard CommandLine.arguments.count==3 else {exit(1)}
let url=URL(fileURLWithPath:CommandLine.arguments[1]);let provider=CommandLine.arguments[2]=="0" ? "Codex" : "Claude Code"
guard let text=try? String(contentsOf:url,encoding:.utf8),!text.isEmpty else {exit(2)}
DispatchQueue.main.async {
 NSApp.activate(ignoringOtherApps:true)
 let alert=NSAlert();alert.messageText="确认语音任务";alert.informativeText="请核对或修改识别文字。确认后将交给 \(provider) 在新的独立目录中创建任务。";alert.addButton(withTitle:"确认发送");alert.addButton(withTitle:"取消")
 let scroll=NSScrollView(frame:NSRect(x:0,y:0,width:440,height:130));scroll.hasVerticalScroller=true
 let view=NSTextView(frame:NSRect(x:0,y:0,width:440,height:130));view.string=text;view.font=NSFont.systemFont(ofSize:15);scroll.documentView=view;alert.accessoryView=scroll
 if alert.runModal() == .alertFirstButtonReturn {let edited=view.string.trimmingCharacters(in:.whitespacesAndNewlines);if edited.isEmpty {reply("empty")} else {reply("confirmed",edited)}} else {reply("cancelled")}
}
app.run()
