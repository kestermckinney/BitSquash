// SPDX-License-Identifier: GPL-3.0-or-later
// Loads the Sushi plugin with Sushi's real plugin API resource when available,
// then exercises image, text and PDF previews through the real renderer.
// Run with: gjs -m tests/sushi_plugin_test.mjs

import Gdk from 'gi://Gdk';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import Gtk from 'gi://Gtk';

const resourcePath = '/usr/share/sushi/org.gnome.NautilusPreviewer.src.gresource';
if (!GLib.file_test(resourcePath, GLib.FileTest.EXISTS)) {
    print('SUSHI_PLUGIN_TEST_SKIP: Sushi resource not installed');
    imports.system.exit(0);
}

let PapersView;
try {
    PapersView = (await import('gi://PapersView')).default;
} catch (_error) {
    print('SUSHI_PLUGIN_TEST_SKIP: Sushi 51+ is not installed');
    imports.system.exit(0);
}

const resource = Gio.Resource.load(resourcePath);
Gio.resources_register(resource);
const script = GLib.canonicalize_filename('extensions/sushi/bitsquash-sushi.js',
                                           GLib.get_current_dir());
const plugin = await import(GLib.filename_to_uri(script, null));
if (!Array.isArray(plugin.contentTypes) || !plugin.contentTypes.includes('application/zip'))
    throw new Error('Sushi plugin is missing archive content types');
if (typeof plugin.Klass !== 'function')
    throw new Error('Sushi plugin is missing its Renderer class');
print(`SUSHI_PLUGIN_TEST_OK: ${plugin.contentTypes.length} content types`);

const cli = GLib.find_program_in_path('bitsquash');
const display = GLib.getenv('WAYLAND_DISPLAY') ?? GLib.getenv('DISPLAY');
if (!cli || !display) {
    print('SUSHI_RENDER_TEST_SKIP: needs bitsquash on PATH and a display');
    imports.system.exit(0);
}

Gtk.init();
const folder = GLib.dir_make_tmp('bitsquash-sushi-test-XXXXXX');
const textPath = GLib.build_filenamev([folder, 'notes.txt']);
const imagePath = GLib.build_filenamev([folder, 'pixel.png']);
const binaryPath = GLib.build_filenamev([folder, 'data.bin']);
const archive = GLib.build_filenamev([folder, 'sample.zip']);
GLib.file_set_contents(textPath, 'hello from the archive preview\nsecond line\n');
// A valid 1x1 transparent PNG.
const pngBytes = GLib.base64_decode(
    'iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII=');
if (!GLib.file_set_contents(imagePath, pngBytes))
    throw new Error('Could not write test PNG');
GLib.file_set_contents(binaryPath, Uint8Array.from([0, 1, 2, 3, 0, 5]));

const inputs = [textPath, imagePath, binaryPath];
const systemPdf = '/usr/share/cups/data/default-testpage.pdf';
let pdfPath = null;
if (GLib.file_test(systemPdf, GLib.FileTest.EXISTS)) {
    try {
        const [, pdfBytes] = GLib.file_get_contents(systemPdf);
        pdfPath = GLib.build_filenamev([folder, 'document.pdf']);
        GLib.file_set_contents(pdfPath, pdfBytes);
        inputs.push(pdfPath);
    } catch (_error) {
        pdfPath = null;
    }
}

const create = Gio.Subprocess.new(
    [cli, 'compress', ...inputs, '--out', archive],
    Gio.SubprocessFlags.STDOUT_SILENCE | Gio.SubprocessFlags.STDERR_SILENCE
);
if (!create.wait_check(null))
    throw new Error('Could not create test archive with bitsquash');

const file = Gio.File.new_for_path(archive);
const info = file.query_info('standard::*', Gio.FileQueryInfoFlags.NONE, null);
const renderer = new plugin.Klass(file, info, {});
const loop = new GLib.MainLoop(null, false);
const started = GLib.get_monotonic_time();

function spinUntil(predicate, message, timeoutSeconds = 12) {
    const deadline = GLib.get_monotonic_time() + timeoutSeconds * 1000 * 1000;
    while (!predicate()) {
        if (GLib.get_monotonic_time() > deadline)
            throw new Error(`Timed out: ${message}`);
        while (GLib.MainContext.default().iteration(false)) {
            // Drain pending idle/async callbacks.
        }
        GLib.usleep(10000);
    }
}

function removeTree(path) {
    try {
        const root = Gio.File.new_for_path(path);
        const enumerator = root.enumerate_children(
            'standard::name,standard::type',
            Gio.FileQueryInfoFlags.NOFOLLOW_SYMLINKS, null);
        let info;
        while ((info = enumerator.next_file(null)) !== null) {
            const child = root.get_child(info.get_name());
            if (info.get_file_type() === Gio.FileType.DIRECTORY)
                removeTree(child.get_path());
            else
                child.delete(null);
        }
        root.delete(null);
    } catch (_error) {
        // Best-effort test cleanup.
    }
}

function descendants(widget) {
    const list = [widget];
    for (let child = widget.get_first_child(); child; child = child.get_next_sibling())
        list.push(...descendants(child));
    return list;
}

function selectRowByPath(path) {
    const index = renderer._rows.findIndex(entry => entry.path === path);
    if (index < 0)
        throw new Error(`Missing row for ${path}`);
    renderer._setPlaying(false);
    renderer._selectRow(index);
    renderer._showRow(index);
    return index;
}

try {
    spinUntil(() => renderer._rows.length >= inputs.length, 'archive listing');
    if (renderer._slides.length < 3)
        throw new Error(`Expected at least 3 previewable entries, got ${renderer._slides.length}`);
    print(`SUSHI_LIST_OK: ${renderer._rows.length} rows, ${renderer._slides.length} previewable`);

    // Text preview.
    selectRowByPath('notes.txt');
    spinUntil(() => !renderer._waiting && renderer._previewStack.visible_child_name === 'text',
              'text preview');
    const textView = descendants(renderer).find(widget => widget instanceof Gtk.TextView);
    if (!textView)
        throw new Error('Text preview has no Gtk.TextView');
    const buffer = textView.get_buffer();
    const [text] = buffer.get_bounds();
    const content = buffer.get_text(text, buffer.get_end_iter(), false);
    if (!content.includes('hello from the archive preview'))
        throw new Error(`Unexpected text preview: ${JSON.stringify(content)}`);
    if (renderer._caption.get_label() !== 'notes.txt')
        throw new Error(`Unexpected caption: ${renderer._caption.get_label()}`);
    print('SUSHI_TEXT_PREVIEW_OK');

    // Image preview.
    selectRowByPath('pixel.png');
    spinUntil(() => !renderer._waiting && renderer._previewStack.visible_child_name === 'image',
              'image preview');
    const picture = descendants(renderer).find(widget => widget instanceof Gtk.Picture);
    if (!picture || !picture.get_paintable())
        throw new Error('Image preview has no paintable');
    print('SUSHI_IMAGE_PREVIEW_OK');

    // Unsupported file shows a message rather than a blank page.
    selectRowByPath('data.bin');
    spinUntil(() => !renderer._waiting && renderer._previewStack.visible_child_name === 'message',
              'unsupported preview message');
    if (renderer._messagePage.title !== 'Unsupported format')
        throw new Error(`Unexpected message title: ${renderer._messagePage.title}`);
    print('SUSHI_UNSUPPORTED_OK');

    // PDF preview when the system has a test PDF.
    if (pdfPath) {
        selectRowByPath('document.pdf');
        spinUntil(() => !renderer._waiting && renderer._previewStack.visible_child_name === 'pdf',
                  'PDF preview');
        const pdfView = descendants(renderer).find(widget => widget instanceof PapersView.View);
        if (!pdfView)
            throw new Error('PDF preview has no PapersView');
        const model = pdfView.model;
        if (!model || !model.get_document() || model.get_document().get_n_pages() < 1)
            throw new Error('PDF preview did not load a document');
        print('SUSHI_PDF_PREVIEW_OK');
    } else {
        print('SUSHI_PDF_PREVIEW_SKIP: no test PDF on this system');
    }

    // Slideshow control state.
    renderer._setPlaying(true);
    if (!renderer._playing || renderer._playTimer === 0)
        throw new Error('Slideshow did not start');
    renderer._setPlaying(false);
    if (renderer._playing || renderer._playTimer !== 0)
        throw new Error('Slideshow did not stop');
    print('SUSHI_SLIDESHOW_OK');
} finally {
    renderer.cleanup();
    removeTree(folder);
    loop.quit();
}
print('SUSHI_RENDER_TEST_OK');
