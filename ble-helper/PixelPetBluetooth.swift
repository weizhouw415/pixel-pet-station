import Foundation
import CoreBluetooth
import CryptoKit

let serviceId = CBUUID(string: "1a68756b-f84e-4fc3-bf5b-96bd4c94d001")
let writeId = CBUUID(string: "1a68756b-f84e-4fc3-bf5b-96bd4c94d002")
let voiceId = CBUUID(string: "1a68756b-f84e-4fc3-bf5b-96bd4c94d004")
let ackId = CBUUID(string: "1a68756b-f84e-4fc3-bf5b-96bd4c94d003")
let expectedName = CommandLine.arguments.count > 1 ? CommandLine.arguments[1] : ""

func emit(_ s: String) { print(s); fflush(stdout) }

final class Helper: NSObject, CBCentralManagerDelegate, CBPeripheralDelegate {
    var manager: CBCentralManager!
    var peripheral: CBPeripheral?
    var writeChar: CBCharacteristic?
    var ackChar: CBCharacteristic?
    var voiceChar: CBCharacteristic?
    var pending: Data?
    var uiQueue = [Data]()
    var writing = false
    var lastAck = Date.distantPast
    var lastWrite = Date.distantPast
    var ready = false
    var voiceKey: SymmetricKey?
    var voiceNonce = Data()
    var voiceBytes = Data()
    var voicePage: UInt8 = 0
    var voiceSequence: UInt32 = 0
    var voiceExpected: Int = 0
    func start() {
        let path=FileManager.default.homeDirectoryForCurrentUser.appendingPathComponent("Library/Application Support/PixelPetStation/runtime/voice-key")
        if let key=try? Data(contentsOf:path), key.count==32 {voiceKey=SymmetricKey(data:key)}
        manager = CBCentralManager(delegate: self, queue: .main)
    }
    func scan() {
        guard manager.state == .poweredOn else { return }
        emit("SCANNING")
        manager.scanForPeripherals(withServices: [serviceId], options: [CBCentralManagerScanOptionAllowDuplicatesKey: false])
    }
    func centralManagerDidUpdateState(_ central: CBCentralManager) {
        if central.state == .poweredOn { scan() }
        else if central.state == .unauthorized { emit("ERROR bluetooth_permission") }
        else if central.state == .poweredOff { emit("ERROR bluetooth_off") }
        else if central.state == .unsupported { emit("ERROR bluetooth_unsupported") }
    }
    func centralManager(_ central: CBCentralManager, didDiscover p: CBPeripheral, advertisementData: [String : Any], rssi RSSI: NSNumber) {
        let name = (advertisementData[CBAdvertisementDataLocalNameKey] as? String) ?? p.name ?? ""
        guard name == expectedName else { return }
        central.stopScan(); peripheral = p; p.delegate = self
        emit("CONNECTING"); central.connect(p, options: nil)
    }
    func centralManager(_ central: CBCentralManager, didConnect p: CBPeripheral) {
        emit("CONNECTED");p.discoverServices([serviceId])
    }
    func centralManager(_ central: CBCentralManager, didFailToConnect p: CBPeripheral, error: Error?) {
        ready=false;peripheral=nil;emit("DISCONNECTED");scan()
    }
    func centralManager(_ central: CBCentralManager, didDisconnectPeripheral p: CBPeripheral, error: Error?) {
        ready=false;writeChar=nil;ackChar=nil;peripheral=nil;writing=false;uiQueue.removeAll();emit("DISCONNECTED");scan()
    }
    func peripheral(_ p: CBPeripheral, didDiscoverServices error: Error?) {
        guard error == nil, let services=p.services else { manager.cancelPeripheralConnection(p);return }
        for s in services where s.uuid == serviceId { p.discoverCharacteristics([writeId,ackId,voiceId], for: s) }
    }
    func peripheral(_ p: CBPeripheral, didDiscoverCharacteristicsFor service: CBService, error: Error?) {
        guard error == nil, let chars=service.characteristics else { manager.cancelPeripheralConnection(p);return }
        for c in chars { if c.uuid == writeId {writeChar=c}; if c.uuid == ackId {ackChar=c}; if c.uuid == voiceId {voiceChar=c} }
        guard writeChar != nil, let a=ackChar else {manager.cancelPeripheralConnection(p);return}
        p.setNotifyValue(true,for:a)
        if let voice=voiceChar {p.setNotifyValue(true,for:voice)}
    }
    func peripheral(_ p: CBPeripheral, didUpdateNotificationStateFor c: CBCharacteristic, error: Error?) {
        guard error == nil else {manager.cancelPeripheralConnection(p);return}
        if c.uuid == voiceId {if c.isNotifying {emit("VOICE_READY")};return}
        guard c.uuid == ackId && c.isNotifying else {return}
        ready=true; lastAck=Date();emit("READY");sendPending()
    }
    func peripheral(_ p: CBPeripheral, didUpdateValueFor c: CBCharacteristic, error: Error?) {
        if c.uuid == ackId && error == nil && c.value == Data([1]) {lastAck=Date();emit("ACK")}
        if c.uuid == voiceId, error == nil, let data=c.value {receiveVoice(data)}
    }
    func receiveVoice(_ data:Data) {
        let bytes=[UInt8](data);guard let type=bytes.first else {return}
        if type == 0xb4 {
            receiveDesktop(data)
            return
        }
        if type == 0xb3 {
            guard bytes.count >= 30, let key=voiceKey else {return}
            do {
                let nonce=try AES.GCM.Nonce(data:Data(bytes[1..<13]))
                let box=try AES.GCM.SealedBox(nonce:nonce,ciphertext:Data(bytes[13..<(bytes.count-16)]),tag:Data(bytes[(bytes.count-16)..<bytes.count]))
                let plain=try AES.GCM.open(box,using:key,authenticating:Data([0xb3]))
                if plain.count == 5 {emit("UI_EVENT "+plain.base64EncodedString())}
            } catch {emit("UI_AUTH_ERROR")}
            return
        }
        if type==0xa1 {
            guard bytes.count==14,bytes[9]<2 else {return}
            let count=Int(UInt32(bytes[10]) | UInt32(bytes[11])<<8 | UInt32(bytes[12])<<16 | UInt32(bytes[13])<<24)
            guard count>=1000 && count<=128000 else {return}
            voiceNonce=Data(bytes[1...8]);voicePage=bytes[9];voiceExpected=count;voiceSequence=0;voiceBytes=Data();emit("VOICE_BEGIN");return
        }
        guard (type==0xa2 || type==0xa3),bytes.count>=22,voiceNonce.count==8,let key=voiceKey else {return}
        let seq=UInt32(bytes[1]) | UInt32(bytes[2])<<8 | UInt32(bytes[3])<<16 | UInt32(bytes[4])<<24
        guard seq==voiceSequence,bytes[5]==voicePage else {voiceNonce=Data();voiceBytes=Data();emit("VOICE_ERROR sequence");return}
        let nonceData=voiceNonce+Data(bytes[1...4]);let cipher=Data(bytes[6..<(bytes.count-16)]);let tag=Data(bytes[(bytes.count-16)..<bytes.count])
        do {
            let nonce=try AES.GCM.Nonce(data:nonceData)
            let box=try AES.GCM.SealedBox(nonce:nonce,ciphertext:cipher,tag:tag)
            let plain=try AES.GCM.open(box,using:key,authenticating:Data(bytes[0..<6]))
            if type==0xa2 {
                guard !plain.isEmpty,voiceBytes.count+plain.count<=voiceExpected else {throw NSError(domain:"PixelPet",code:1)}
                voiceBytes.append(plain);voiceSequence += 1
            } else {
                guard plain.isEmpty,voiceBytes.count==voiceExpected else {throw NSError(domain:"PixelPet",code:2)}
                emit("VOICE_DATA \(voicePage) \(voiceBytes.base64EncodedString())")
                voiceNonce=Data();voiceBytes=Data()
            }
        } catch {voiceNonce=Data();voiceBytes=Data();emit("VOICE_ERROR authentication")}
    }
    func peripheral(_ p: CBPeripheral, didWriteValueFor c: CBCharacteristic, error: Error?) {
        writing=false
        if error != nil {emit("ERROR write");manager.cancelPeripheralConnection(p);return}
        sendPending()
    }
    func enqueue(_ bytes: Data) {pending=bytes;sendPending()}
    func seal(_ plain: Data, type: UInt8) throws -> Data? {
        guard let key=voiceKey else {return nil}
        let sealed=try AES.GCM.seal(plain,using:key,authenticating:Data([type]))
        guard let combined=sealed.combined else {return nil}
        return Data([type])+combined
    }
    func receiveDesktop(_ data: Data) {
        guard (47...51).contains(data.count), data.first == 0xb4, let key=voiceKey,
              let box=try? AES.GCM.SealedBox(combined:Data(data.dropFirst())),
              let plain=try? AES.GCM.open(box,using:key,authenticating:Data([0xb4])) else {return}
        emit("DESK_EVENT "+plain.base64EncodedString())
    }
    func enqueueUI(_ plain: Data, type: UInt8 = 0xb2, usb: Bool = false) {
        guard usb || ready else {
            if type == 0xb2 {emit("UI_SEND_ERROR")}
            return
        }
        do {
            guard let packet=try seal(plain,type:type) else {
                if type == 0xb2 {emit("UI_SEND_ERROR")}
                return
            }
            if usb {emit("DESK_USB "+packet.map {String(format:"%02x",$0)}.joined())}
            else {uiQueue.append(packet);sendPending()}
        } catch {
            if type == 0xb2 {emit("UI_SEND_ERROR")}
        }
    }
    func sendPending() {
        guard ready, !writing, let p=peripheral, let c=writeChar else {return}
        let data: Data
        if !uiQueue.isEmpty {data=uiQueue.removeFirst()}
        else if let value=pending {data=value;pending=nil;lastWrite=Date()}
        else {return}
        writing=true;p.writeValue(data,for:c,type:.withResponse)
    }
    func check() {
        if ready && lastWrite > lastAck && Date().timeIntervalSince(lastAck)>12, let p=peripheral {
            emit("ERROR ack_timeout");manager.cancelPeripheralConnection(p)
        }
    }
}
let helper=Helper();helper.start()
DispatchQueue.global(qos:.utility).async {
    while let line=readLine() {
        let text=line.trimmingCharacters(in:.whitespacesAndNewlines)
        if text.hasPrefix("DESK ") || text.hasPrefix("DESK_USB ") || text.hasPrefix("DESK_IN ") {
            let fields=text.split(separator:" ",maxSplits:1)
            guard fields.count==2, let data=Data(base64Encoded:String(fields[1])), data.count <= 120 else {continue}
            let command=fields[0]
            DispatchQueue.main.async {
                if command=="DESK_IN" {helper.receiveDesktop(data)}
                else {helper.enqueueUI(data,type:0xb5,usb:command=="DESK_USB")}
            }
            continue
        }
        if text.hasPrefix("UI ") {
            if let plain=Data(base64Encoded:String(text.dropFirst(3))), plain.count <= 120 {DispatchQueue.main.async {helper.enqueueUI(plain)}}
            continue
        }
        guard text.count == 24 || text.count == 40 || text.count == 48 || text.count == 56 || text.count == 64 else {continue}
        var bytes=[UInt8](); var cursor=text.startIndex;var valid=true
        while cursor < text.endIndex {
            guard let end=text.index(cursor,offsetBy:2,limitedBy:text.endIndex), let b=UInt8(text[cursor..<end],radix:16) else {valid=false;break}
            bytes.append(b);cursor=end
        }
        if valid && (bytes.count==12 || bytes.count==20 || bytes.count==24 || bytes.count==28 || bytes.count==32) {let data=Data(bytes);DispatchQueue.main.async {helper.enqueue(data)}}
    }
    DispatchQueue.main.async {exit(0)}
}
Timer.scheduledTimer(withTimeInterval:5,repeats:true) {_ in helper.check()}
RunLoop.main.run()
