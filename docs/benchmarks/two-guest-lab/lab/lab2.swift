import Foundation
import Virtualization

// Two disposable guests joined by one private virtual ethernet link.
// The link is a datagram socket pair inside this process. Neither guest has
// any other network device, disk or shared directory, so nothing can reach
// the host network. Each guest writes its serial console to its own file.
//
//   lab2 KERNEL RAMDISK GATEWAY_LOG CLIENT_LOG TIMEOUT_SECONDS
final class Guest: NSObject, VZVirtualMachineDelegate {
    let vm: VZVirtualMachine
    let primary: Bool
    init(kernel: String, ramdisk: String, role: String, log: String, link: Int32, mac: String, primary: Bool) throws {
        self.primary = primary
        let loader = VZLinuxBootLoader(kernelURL: URL(fileURLWithPath: kernel))
        loader.initialRamdiskURL = URL(fileURLWithPath: ramdisk)
        loader.commandLine = "console=hvc0 panic=-1 rdinit=/init fwrole=" + role
        FileManager.default.createFile(atPath: log, contents: nil)
        let port = VZVirtioConsoleDeviceSerialPortConfiguration()
        port.attachment = VZFileHandleSerialPortAttachment(fileHandleForReading: nil,
                                                           fileHandleForWriting: FileHandle(forWritingAtPath: log)!)
        let net = VZVirtioNetworkDeviceConfiguration()
        net.attachment = VZFileHandleNetworkDeviceAttachment(fileHandle: FileHandle(fileDescriptor: link))
        net.macAddress = VZMACAddress(string: mac)!
        let config = VZVirtualMachineConfiguration()
        // LAB_CPUS sets the virtual CPUs of each guest. Four is the default.
        config.cpuCount = Int(ProcessInfo.processInfo.environment["LAB_CPUS"] ?? "4") ?? 4
        config.memorySize = 2048 * 1024 * 1024
        config.bootLoader = loader
        config.serialPorts = [port]
        config.networkDevices = [net]
        config.entropyDevices = [VZVirtioEntropyDeviceConfiguration()]
        try config.validate()
        vm = VZVirtualMachine(configuration: config)
        super.init()
        vm.delegate = self
    }
    // The gateway guest drives the run and powers off when it is finished.
    func guestDidStop(_ virtualMachine: VZVirtualMachine) { if primary { exit(0) } }
    func virtualMachine(_ virtualMachine: VZVirtualMachine, didStopWithError error: Error) {
        print(error)
        exit(1)
    }
}
let args = CommandLine.arguments
guard args.count == 6, VZVirtualMachine.isSupported, let limit = Double(args[5]) else { exit(2) }
var pair: [Int32] = [0, 0]
guard socketpair(AF_UNIX, SOCK_DGRAM, 0, &pair) == 0 else { exit(3) }
for fd in pair {
    var send: Int32 = 2 << 20, receive: Int32 = 8 << 20
    setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &send, socklen_t(MemoryLayout<Int32>.size))
    setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &receive, socklen_t(MemoryLayout<Int32>.size))
}
let gateway = try Guest(kernel: args[1], ramdisk: args[2], role: "gw", log: args[3], link: pair[0],
                        mac: "02:00:00:00:00:02", primary: true)
let client = try Guest(kernel: args[1], ramdisk: args[2], role: "cl", log: args[4], link: pair[1],
                       mac: "02:00:00:00:00:01", primary: false)
for guest in [client, gateway] {
    guest.vm.start { result in
        if case .failure(let error) = result { print(error); exit(1) }
    }
}
DispatchQueue.main.asyncAfter(deadline: .now() + limit) { exit(124) }
dispatchMain()
