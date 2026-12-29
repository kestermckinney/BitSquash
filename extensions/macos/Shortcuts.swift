import AppIntents
import AppKit
import ExtensionFoundation
import UniformTypeIdentifiers

private enum ArchiveError: LocalizedError {
    case missingApp
    case command(String)

    var errorDescription: String? {
        switch self {
        case .missingApp: return "The BitSquash app could not be found."
        case .command(let details): return details
        }
    }
}

private struct Invocation {
    let work = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString, isDirectory: true)

    init() throws {
        try FileManager.default.createDirectory(at: work, withIntermediateDirectories: true)
    }

    static func app() throws -> URL {
        var url = Bundle.main.bundleURL
        for _ in 0..<6 {
            if url.pathExtension == "app" { return url }
            url.deleteLastPathComponent()
        }
        throw ArchiveError.missingApp
    }

    func localFile(_ file: IntentFile) throws -> URL {
        if let url = file.fileURL { return url }
        let target = work.appendingPathComponent((file.filename as NSString).lastPathComponent)
        try file.data.write(to: target, options: .withoutOverwriting)
        return target
    }

    func command(_ arguments: [String], files: [URL]) throws -> String {
        let access = files.filter { $0.startAccessingSecurityScopedResource() }
        defer { access.forEach { $0.stopAccessingSecurityScopedResource() } }
        let binary = try Self.app().appendingPathComponent("Contents/Helpers/bitsquash")
        let output = work.appendingPathComponent(UUID().uuidString)
        FileManager.default.createFile(atPath: output.path, contents: nil)
        let handle = try FileHandle(forWritingTo: output)
        defer { try? handle.close() }
        let process = Process()
        process.executableURL = binary
        process.arguments = arguments
        process.standardOutput = handle
        process.standardError = handle
        try process.run()
        process.waitUntilExit()
        let result = try String(contentsOf: output, encoding: .utf8)
        if process.terminationStatus != 0 {
            throw ArchiveError.command(result.trimmingCharacters(in: .whitespacesAndNewlines))
        }
        return result
    }

    func extractedFiles(at output: URL) throws -> [IntentFile] {
        guard let items = FileManager.default.enumerator(at: output, includingPropertiesForKeys: [.isRegularFileKey]) else {
            return []
        }
        var files: [IntentFile] = []
        for case let url as URL in items {
            if try url.resourceValues(forKeys: [.isRegularFileKey]).isRegularFile == true {
                files.append(IntentFile(fileURL: url, filename: url.lastPathComponent, type: .data))
            }
        }
        return files
    }

    func presetArgument(_ preset: String?) -> [String] {
        guard let preset, !preset.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else { return [] }
        return ["--preset", preset]
    }
}

struct CompressFiles: AppIntent {
    static let title: LocalizedStringResource = "Compress Files"
    static let description = IntentDescription("Create an archive and return it to the next action.")
    @Parameter(title: "Files") var files: [IntentFile]
    @Parameter(title: "Preset Name") var preset: String?
    @Parameter(title: "Format Extension", default: "zip") var format: String

    func perform() async throws -> some IntentResult & ReturnsValue<IntentFile> {
        let work = try Invocation()
        let inputs = try files.map(work.localFile)
        let suffix = format.trimmingCharacters(in: .whitespacesAndNewlines)
        guard suffix.range(of: #"^[A-Za-z0-9.]{1,12}$"#, options: .regularExpression) != nil,
              !suffix.hasPrefix(".") else { throw ArchiveError.command("Choose a format extension, such as zip or tar.gz.") }
        let output = work.work.appendingPathComponent("Archive." + suffix)
        _ = try work.command(["compress"] + inputs.map(\.path) +
            ["--out", output.path, "--format", suffix] + work.presetArgument(preset), files: inputs)
        return .result(value: IntentFile(fileURL: output, filename: output.lastPathComponent, type: .archive))
    }
}

struct ExtractArchive: AppIntent {
    static let title: LocalizedStringResource = "Extract Archive"
    static let description = IntentDescription("Extract an archive and return the files.")
    @Parameter(title: "Archive") var archive: IntentFile
    @Parameter(title: "Preset Name") var preset: String?

    func perform() async throws -> some IntentResult & ReturnsValue<[IntentFile]> {
        let work = try Invocation()
        let input = try work.localFile(archive)
        let output = work.work.appendingPathComponent("Extracted", isDirectory: true)
        _ = try work.command(["extract", input.path, "--to", output.path, "--no-overwrite"] +
            work.presetArgument(preset), files: [input])
        return .result(value: try work.extractedFiles(at: output))
    }
}

struct TestArchive: AppIntent {
    static let title: LocalizedStringResource = "Test Archive"
    @Parameter(title: "Archive") var archive: IntentFile

    func perform() async throws -> some IntentResult & ReturnsValue<Bool> {
        let work = try Invocation()
        let input = try work.localFile(archive)
        defer { try? FileManager.default.removeItem(at: work.work) }
        do {
            _ = try work.command(["test", input.path], files: [input])
            return .result(value: true)
        } catch ArchiveError.command {
            return .result(value: false)
        }
    }
}

struct ListArchiveContents: AppIntent {
    static let title: LocalizedStringResource = "List Archive Contents"
    @Parameter(title: "Archive") var archive: IntentFile

    func perform() async throws -> some IntentResult & ReturnsValue<[String]> {
        let work = try Invocation()
        let input = try work.localFile(archive)
        defer { try? FileManager.default.removeItem(at: work.work) }
        let value = try work.command(["list", input.path, "--json"], files: [input])
        struct Listing: Decodable {
            struct Entry: Decodable { let path: String }
            let entries: [Entry]
        }
        let listing = try JSONDecoder().decode(Listing.self, from: Data(value.utf8))
        return .result(value: listing.entries.map(\.path))
    }
}

struct GetArchiveInfo: AppIntent {
    static let title: LocalizedStringResource = "Get Archive Info"
    @Parameter(title: "Archive") var archive: IntentFile

    func perform() async throws -> some IntentResult & ReturnsValue<String> {
        let work = try Invocation()
        let input = try work.localFile(archive)
        defer { try? FileManager.default.removeItem(at: work.work) }
        return .result(value: try work.command(["info", input.path, "--json"], files: [input]))
    }
}

struct OpenArchive: AppIntent {
    static let title: LocalizedStringResource = "Open Archive"
    @Parameter(title: "Archive") var archive: IntentFile

    @MainActor
    func perform() async throws -> some IntentResult {
        let work = try Invocation()
        let input = try work.localFile(archive)
        let access = input.startAccessingSecurityScopedResource()
        defer { if access { input.stopAccessingSecurityScopedResource() } }
        _ = try await NSWorkspace.shared.open([input], withApplicationAt: Invocation.app(),
                                               configuration: NSWorkspace.OpenConfiguration())
        return .result()
    }
}

struct ArchiveShortcuts: AppShortcutsProvider {
    static var appShortcuts: [AppShortcut] {
        AppShortcut(intent: ListArchiveContents(), phrases: ["List an archive with \(.applicationName)"],
                    shortTitle: "List Archive", systemImageName: "list.bullet.rectangle")
        AppShortcut(intent: TestArchive(), phrases: ["Test an archive with \(.applicationName)"],
                    shortTitle: "Test Archive", systemImageName: "checkmark.shield")
    }
}

@main
struct BitSquashShortcuts: AppIntentsExtension {}
