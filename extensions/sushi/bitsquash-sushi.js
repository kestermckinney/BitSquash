// SPDX-License-Identifier: GPL-3.0-or-later
// Read-only archive preview for GNOME Sushi 51+.
//
// Like the Windows Explorer and Finder previews, this shows the image, PDF and
// text files inside an archive in turn, with the archive's file list below.
// The plugin itself never reads archive formats: the bitsquash CLI lists
// entries and extracts one selected preview file at a time.

import Adw from 'gi://Adw';
import Gdk from 'gi://Gdk';
import Gio from 'gi://Gio';
import GLib from 'gi://GLib';
import GObject from 'gi://GObject';
import Gtk from 'gi://Gtk';
import PapersDocument from 'gi://PapersDocument';
import PapersView from 'gi://PapersView';

import {Renderer, ResizePolicy} from 'resource://org/gnome/NautilusPreviewer/plugin-api-1.js';

const MAX_ROWS = 500;
const MAX_PREVIEW_BYTES = 50 * 1024 * 1024;
const MAX_TEXT_BYTES = 256 * 1024;
const SLIDE_MS = 4000;

const IMAGE_EXTENSIONS = new Set([
    'png', 'jpg', 'jpeg', 'jpe', 'jfif', 'gif', 'bmp', 'dib', 'ico', 'tif', 'tiff',
    'webp', 'heic', 'heif', 'avif', 'jxr', 'wdp', 'dng',
]);

const TEXT_EXTENSIONS = new Set([
    'txt', 'md', 'markdown', 'log', 'csv', 'tsv', 'json', 'xml', 'html', 'htm',
    'css', 'js', 'ts', 'tsx', 'jsx', 'c', 'cc', 'cpp', 'cxx', 'h', 'hpp', 'm',
    'mm', 'cs', 'java', 'kt', 'swift', 'go', 'rs', 'py', 'rb', 'php', 'lua', 'sql',
    'sh', 'ps1', 'bat', 'cmd', 'ini', 'cfg', 'conf', 'toml', 'yaml', 'yml', 'cmake',
    'srt', 'svg',
]);

export const contentTypes = [
    'application/zip',
    'application/x-zip-compressed',
    'application/x-7z-compressed',
    'application/x-rar',
    'application/vnd.rar',
    'application/x-rar-compressed',
    'application/x-tar',
    'application/x-gtar',
    'application/gzip',
    'application/x-gzip',
    'application/x-compressed-tar',
    'application/x-bzip',
    'application/x-bzip2',
    'application/x-xz',
    'application/x-lzma',
    'application/zstd',
    'application/x-zstd',
    'application/x-compress',
    'application/x-cpio',
    'application/x-xar',
    'application/x-iso9660-image',
    'application/x-cd-image',
    'application/vnd.ms-cab-compressed',
    'application/x-deb',
    'application/vnd.debian.binary-package',
    'application/x-rpm',
    'application/epub+zip',
    'application/java-archive',
    'application/x-java-archive',
    'application/vnd.comicbook+zip',
    'application/vnd.comicbook-rar',
    'application/x-cbz',
    'application/x-cbr',
];

let papersInitialized = false;

function ensurePapers() {
    if (papersInitialized)
        return;
    PapersDocument.init();
    GObject.type_ensure(PapersView.View);
    papersInitialized = true;
}

function findCli() {
    for (const candidate of ['/usr/bin/bitsquash', '/usr/local/bin/bitsquash']) {
        if (GLib.file_test(candidate, GLib.FileTest.IS_EXECUTABLE))
            return candidate;
    }
    const found = GLib.find_program_in_path('bitsquash');
    return found ?? null;
}

function formatSize(bytes) {
    let value = Number(bytes) || 0;
    const units = ['B', 'KB', 'MB', 'GB', 'TB'];
    let unit = 0;
    while (value >= 1024 && unit < units.length - 1) {
        value /= 1024;
        unit++;
    }
    if (unit === 0)
        return `${Math.round(value)} B`;
    return `${value.toFixed(value >= 10 ? 0 : 1)} ${units[unit]}`;
}

function extensionFor(path) {
    const name = path.toLowerCase();
    const slash = name.lastIndexOf('/');
    const dot = name.lastIndexOf('.');
    if (dot <= slash + 1 || dot === name.length - 1)
        return '';
    return name.slice(dot + 1);
}

function kindFor(entry) {
    if (entry.directory)
        return null;
    const extension = extensionFor(entry.path);
    if (extension === 'pdf')
        return 'pdf';
    if (IMAGE_EXTENSIONS.has(extension))
        return 'image';
    if (TEXT_EXTENSIONS.has(extension))
        return 'text';
    return null;
}

function rowIcon(entry, kind) {
    if (entry.directory)
        return 'folder-symbolic';
    if (kind === 'image')
        return 'image-x-generic-symbolic';
    if (kind === 'pdf')
        return 'x-office-document-symbolic';
    if (kind === 'text')
        return 'text-x-generic-symbolic';
    return 'unknown-filename-symbolic';
}

function statusPage(title, description) {
    return new Adw.StatusPage({
        title,
        description,
        icon_name: 'package-x-generic-symbolic',
    });
}

function outputOf(values) {
    if (!values)
        return {stdout: '', stderr: ''};
    if (Array.isArray(values)) {
        if (typeof values[0] === 'boolean')
            return {stdout: values[1] ?? '', stderr: values[2] ?? ''};
        return {stdout: values[0] ?? '', stderr: values[1] ?? ''};
    }
    return {stdout: values.stdout ?? '', stderr: values.stderr ?? ''};
}

function removeTree(path) {
    if (!path)
        return;
    try {
        const file = Gio.File.new_for_path(path);
        const enumerator = file.enumerate_children(
            'standard::name,standard::type',
            Gio.FileQueryInfoFlags.NOFOLLOW_SYMLINKS, null);
        let info;
        while ((info = enumerator.next_file(null)) !== null) {
            const child = file.get_child(info.get_name());
            if (info.get_file_type() === Gio.FileType.DIRECTORY)
                removeTree(child.get_path());
            else
                child.delete(null);
        }
        file.delete(null);
    } catch (_error) {
        // Temporary cleanup is best-effort.
    }
}

function findFile(directory) {
    try {
        const root = Gio.File.new_for_path(directory);
        const enumerator = root.enumerate_children(
            'standard::name,standard::type',
            Gio.FileQueryInfoFlags.NOFOLLOW_SYMLINKS, null);
        let info;
        while ((info = enumerator.next_file(null)) !== null) {
            const child = root.get_child(info.get_name());
            if (info.get_file_type() === Gio.FileType.DIRECTORY) {
                const nested = findFile(child.get_path());
                if (nested)
                    return nested;
            } else {
                return child.get_path();
            }
        }
    } catch (_error) {
        return null;
    }
    return null;
}

function hasNul(bytes) {
    const limit = Math.min(bytes.length, 8192);
    for (let index = 0; index < limit; index++) {
        if (bytes[index] === 0)
            return true;
    }
    return false;
}

function labelRow(entry, kind) {
    const box = new Gtk.Box({
        orientation: Gtk.Orientation.HORIZONTAL,
        spacing: 12,
        margin_top: 6,
        margin_bottom: 6,
        margin_start: 12,
        margin_end: 12,
    });
    const icon = new Gtk.Image({
        icon_name: rowIcon(entry, kind),
        valign: Gtk.Align.CENTER,
    });
    const name = new Gtk.Label({
        label: entry.path + (entry.directory ? '/' : ''),
        xalign: 0,
        hexpand: true,
        ellipsize: 3, // Pango.EllipsizeMode.END
    });
    const size = new Gtk.Label({
        label: entry.directory ? '' : formatSize(entry.size),
        xalign: 1,
        css_classes: ['dim-label'],
    });
    box.append(icon);
    box.append(name);
    box.append(size);
    return box;
}

export const Klass = class BitsquashArchiveRenderer extends Adw.Bin {
    static {
        GObject.registerClass({
            Implements: [Renderer],
        }, this);
    }

    constructor(file, fileInfo, constructProperties = {}) {
        super(constructProperties);

        this._path = file.get_path ? file.get_path() : null;
        this._entries = [];
        this._rows = [];
        this._slides = [];
        this._current = -1;
        this._generation = 0;
        this._process = null;
        this._extractProcess = null;
        this._pdfJob = null;
        this._tempDir = null;
        this._playTimer = 0;
        this._playing = false;
        this._waiting = false;
        this._selecting = false;
        this._cli = null;

        this._root = new Gtk.Box({
            orientation: Gtk.Orientation.VERTICAL,
            vexpand: true,
            hexpand: true,
            spacing: 0,
        });
        this.set_child(this._root);

        this._previewStack = new Gtk.Stack({
            vexpand: true,
            hexpand: true,
            transition_type: Gtk.StackTransitionType.CROSSFADE,
        });
        this._loadingPage = statusPage('Opening archive…', 'Reading the archive listing.');
        this._messagePage = statusPage('Archive', '');
        this._previewStack.add_named(this._loadingPage, 'loading');
        this._previewStack.add_named(this._messagePage, 'message');
        this._previewStack.visible_child_name = 'loading';
        this._root.append(this._previewStack);

        const makeButton = (iconName, tooltip) => new Gtk.Button({
            icon_name: iconName,
            tooltip_text: tooltip,
            css_classes: ['flat'],
            valign: Gtk.Align.CENTER,
        });
        this._previousButton = makeButton('go-previous-symbolic', 'Previous file');
        this._playButton = makeButton('media-playback-start-symbolic', 'Play');
        this._nextButton = makeButton('go-next-symbolic', 'Next file');
        this._caption = new Gtk.Label({
            label: '',
            xalign: 0,
            hexpand: true,
            ellipsize: 3,
            selectable: false,
        });
        this._counter = new Gtk.Label({
            label: '',
            css_classes: ['dim-label'],
        });
        this._previousButton.connect('clicked', () => {
            this._setPlaying(false);
            this._step(-1);
        });
        this._playButton.connect('clicked', () => this._setPlaying(!this._playing));
        this._nextButton.connect('clicked', () => {
            this._setPlaying(false);
            this._step(1);
        });
        const nav = new Gtk.Box({
            orientation: Gtk.Orientation.HORIZONTAL,
            spacing: 6,
            margin_top: 4,
            margin_bottom: 4,
            margin_start: 8,
            margin_end: 8,
        });
        nav.append(this._previousButton);
        nav.append(this._playButton);
        nav.append(this._nextButton);
        nav.append(this._caption);
        nav.append(this._counter);
        this._root.append(nav);

        this._list = new Gtk.ListBox({
            selection_mode: Gtk.SelectionMode.SINGLE,
            activate_on_single_click: true,
        });
        this._list.connect('row-selected', (_box, row) => {
            if (this._selecting || row === null)
                return;
            this._setPlaying(false);
            this._chooseRow(row.get_index());
        });
        this._listScroll = new Gtk.ScrolledWindow({
            vexpand: false,
            hexpand: true,
            height_request: 140,
            min_content_height: 90,
            child: this._list,
        });
        this._root.append(this._listScroll);
        this._updateNavControls();

        if (!this._path) {
            this._showMessage('Archive', 'Only local archive files can be previewed.');
            this.markReady();
            return;
        }

        this.markReady();
        this._load();
    }

    get resizePolicy() {
        return ResizePolicy.MAX_SIZE;
    }

    _updateNavControls() {
        const many = this._slides.length > 1;
        this._previousButton.set_sensitive(many);
        this._nextButton.set_sensitive(many);
        this._playButton.set_sensitive(many);
        this._playButton.set_icon_name(this._playing
            ? 'media-playback-pause-symbolic' : 'media-playback-start-symbolic');
        this._playButton.set_tooltip_text(this._playing ? 'Pause' : 'Play');
    }

    _showMessage(title, description) {
        if (this.cancellable.is_cancelled())
            return;
        this._messagePage.title = title;
        this._messagePage.description = description;
        this._previewStack.visible_child_name = 'message';
    }

    _addContent(name, widget) {
        for (const oldName of ['image', 'text', 'pdf']) {
            const old = this._previewStack.get_child_by_name(oldName);
            if (old)
                this._previewStack.remove(old);
        }
        this._previewStack.add_named(widget, name);
        this._previewStack.visible_child_name = name;
    }

    _stopTimer() {
        if (this._playTimer) {
            GLib.source_remove(this._playTimer);
            this._playTimer = 0;
        }
    }

    _schedulePlay() {
        this._stopTimer();
        if (!this._playing || this._slides.length <= 1)
            return;
        this._playTimer = GLib.timeout_add(GLib.PRIORITY_DEFAULT, SLIDE_MS, () => {
            this._playTimer = 0;
            if (!this.cancellable.is_cancelled() && this._playing && !this._waiting)
                this._step(1);
            else
                this._schedulePlay();
            return GLib.SOURCE_REMOVE;
        });
    }

    _setPlaying(playing) {
        this._playing = playing && this._slides.length > 1;
        this._updateNavControls();
        if (!this._playing)
            this._stopTimer();
        else if (!this._waiting)
            this._schedulePlay();
    }

    _afterLoad() {
        this._waiting = false;
        if (this._playing && this._slides.length > 1)
            this._schedulePlay();
    }

    _cancelActive() {
        this._generation++;
        if (this._extractProcess) {
            try {
                this._extractProcess.force_exit();
            } catch (_error) {
                // Already exited.
            }
            this._extractProcess = null;
        }
        if (this._pdfJob) {
            try {
                this._pdfJob.cancel();
            } catch (_error) {
                // Already finished.
            }
            this._pdfJob = null;
        }
        if (this._tempDir) {
            removeTree(this._tempDir);
            this._tempDir = null;
        }
        this._waiting = false;
    }

    _load() {
        const cli = findCli();
        if (!cli) {
            this._showMessage('BitSquash', 'The bitsquash command-line tool is not installed.');
            return;
        }
        this._cli = cli;
        try {
            const launcher = new Gio.SubprocessLauncher({
                flags: Gio.SubprocessFlags.STDOUT_PIPE | Gio.SubprocessFlags.STDERR_PIPE,
            });
            this._process = launcher.spawnv([cli, 'list', this._path, '--json']);
        } catch (error) {
            this._showMessage('Cannot open archive', error.message);
            return;
        }
        this._process.communicate_utf8_async(null, this.cancellable, (process, result) => {
            this._process = null;
            let values;
            try {
                values = process.communicate_utf8_finish(result);
            } catch (error) {
                if (!this.cancellable.is_cancelled())
                    this._showMessage('Cannot open archive', error.message);
                return;
            }
            if (this.cancellable.is_cancelled())
                return;
            const {stdout, stderr} = outputOf(values);
            if (process.get_if_exited() && process.get_exit_status() !== 0) {
                const message = (stderr || stdout).trim();
                this._showMessage('Cannot open archive',
                    message || 'BitSquash could not read this archive.');
                return;
            }
            let listing;
            try {
                listing = JSON.parse(stdout);
            } catch (_error) {
                this._showMessage('Cannot open archive', 'The archive listing could not be read.');
                return;
            }
            this._buildRows(listing.entries ?? []);
        });
    }

    _buildRows(entries) {
        this._entries = entries;
        this._rows = entries.slice(0, MAX_ROWS);
        this._slides = [];
        for (let index = 0; index < this._rows.length; index++) {
            const entry = this._rows[index];
            entry._kind = kindFor(entry);
            entry._bytes = Number(entry.size) || 0;
            if (!entry.directory && !entry.encrypted && entry._bytes > 0 && entry._kind)
                this._slides.push(index);
            this._list.append(new Gtk.ListBoxRow({
                child: labelRow(entry, entry._kind),
            }));
        }
        if (entries.length > MAX_ROWS) {
            const more = new Gtk.Label({
                label: `and ${entries.length - MAX_ROWS} more — open in BitSquash to see all`,
                css_classes: ['dim-label'],
                margin_top: 8,
                margin_bottom: 8,
            });
            this._root.append(more);
        }
        this._updateNavControls();
        if (this._rows.length === 0) {
            this._showMessage('Empty archive', 'This archive is empty.');
            return;
        }
        if (this._slides.length === 0) {
            this._showMessage('No previews', 'Nothing in this archive can be previewed.');
            return;
        }
        const first = this._slides[0];
        this._selectRow(first);
        this._playing = this._slides.length > 1;
        this._updateNavControls();
        this._showRow(first);
    }

    _selectRow(index) {
        const row = this._list.get_row_at_index(index);
        if (!row)
            return;
        this._selecting = true;
        this._list.select_row(row);
        this._selecting = false;
    }

    _step(offset) {
        if (this._slides.length === 0)
            return;
        let target;
        if (offset > 0)
            target = this._slides.find(index => index > this._current);
        else
            target = [...this._slides].reverse().find(index => index < this._current);
        if (target === undefined)
            target = offset > 0 ? this._slides[0] : this._slides[this._slides.length - 1];
        this._selectRow(target);
        this._showRow(target);
    }

    _chooseRow(index) {
        const row = this._rows[index];
        if (!row)
            return;
        if (!row.directory) {
            this._showRow(index);
            return;
        }
        const prefix = row.path + '/';
        const first = this._slides.find(slide => this._rows[slide].path.startsWith(prefix));
        if (first !== undefined) {
            this._selectRow(first);
            this._showRow(first);
            return;
        }
        this._stopTimer();
        this._cancelActive();
        this._current = index;
        this._caption.set_label(row.path + '/');
        this._counter.set_label('');
        this._showMessage('Folder', 'Nothing in this folder can be previewed.');
    }

    _showRow(index) {
        const row = this._rows[index];
        if (!row)
            return;
        this._stopTimer();
        this._current = index;
        this._caption.set_label(row.path);
        const position = this._slides.indexOf(index);
        this._counter.set_label(position >= 0 ? `${position + 1} of ${this._slides.length}` : '');
        this._cancelActive();
        const generation = this._generation;

        if (row.encrypted) {
            this._showMessage('Encrypted file',
                'This file is encrypted. Open the archive in BitSquash to see it.');
            this._afterLoad();
            return;
        }
        if (row._bytes === 0) {
            this._showMessage('Empty file', 'This file is empty.');
            this._afterLoad();
            return;
        }
        if (row._bytes > MAX_PREVIEW_BYTES) {
            this._showMessage('Too large', 'This file is too large to preview.');
            this._afterLoad();
            return;
        }
        if (!row._kind) {
            this._showMessage('Unsupported format', 'This file cannot be previewed.');
            this._afterLoad();
            return;
        }

        this._waiting = true;
        const directory = GLib.dir_make_tmp('bitsquash-preview-XXXXXX');
        if (!directory) {
            this._showMessage('Cannot preview', 'Could not create a temporary folder.');
            this._afterLoad();
            return;
        }
        this._tempDir = directory;
        let process;
        try {
            process = Gio.Subprocess.new(
                [this._cli, 'extract', this._path, '--to', directory,
                 '--files', row.path, '--flat', '--no-overwrite'],
                Gio.SubprocessFlags.STDOUT_SILENCE | Gio.SubprocessFlags.STDERR_PIPE);
        } catch (error) {
            this._showMessage('Cannot preview', error.message);
            this._afterLoad();
            return;
        }
        this._extractProcess = process;
        process.communicate_utf8_async(null, this.cancellable, (proc, result) => {
            if (this._extractProcess === proc)
                this._extractProcess = null;
            if (generation !== this._generation || this.cancellable.is_cancelled())
                return;
            let values;
            try {
                values = proc.communicate_utf8_finish(result);
            } catch (error) {
                this._showMessage('Cannot preview', error.message);
                this._afterLoad();
                return;
            }
            const {stderr} = outputOf(values);
            if (!proc.get_if_exited() || proc.get_exit_status() !== 0) {
                this._showMessage('Cannot preview',
                    stderr.trim() || 'This file could not be extracted.');
                this._afterLoad();
                return;
            }
            const file = findFile(directory);
            if (!file) {
                this._showMessage('Cannot preview', 'The extracted file was not found.');
                this._afterLoad();
                return;
            }
            this._showExtracted(row, file, generation);
        });
    }

    _showExtracted(row, file, generation) {
        if (generation !== this._generation || this.cancellable.is_cancelled())
            return;
        if (row._kind === 'text') {
            let contents;
            try {
                const [ok, bytes] = GLib.file_get_contents(file);
                if (!ok)
                    throw new Error('Cannot read the text file.');
                contents = bytes;
            } catch (error) {
                this._showMessage('Cannot preview', error.message);
                this._afterLoad();
                return;
            }
            const cut = contents.length > MAX_TEXT_BYTES;
            const visible = cut ? contents.slice(0, MAX_TEXT_BYTES) : contents;
            if (hasNul(visible)) {
                this._showMessage('Cannot preview', 'This file is not plain text.');
                this._afterLoad();
                return;
            }
            let text = new TextDecoder('utf-8').decode(visible);
            if (cut)
                text += '\n…';
            const view = new Gtk.TextView({
                editable: false,
                cursor_visible: false,
                wrap_mode: Gtk.WrapMode.WORD_CHAR,
                monospace: true,
                left_margin: 12,
                right_margin: 12,
                top_margin: 10,
                bottom_margin: 10,
                hexpand: true,
                vexpand: true,
            });
            view.get_buffer().set_text(text, -1);
            this._addContent('text', new Gtk.ScrolledWindow({
                vexpand: true,
                hexpand: true,
                child: view,
            }));
            this._afterLoad();
            return;
        }
        if (row._kind === 'image') {
            try {
                const texture = Gdk.Texture.new_from_filename(file);
                this._addContent('image', new Gtk.Picture({
                    paintable: texture,
                    content_fit: Gtk.ContentFit.CONTAIN,
                    can_shrink: true,
                    hexpand: true,
                    vexpand: true,
                }));
            } catch (_error) {
                this._showMessage('Cannot preview', 'This image could not be decoded.');
            }
            this._afterLoad();
            return;
        }
        if (row._kind === 'pdf') {
            try {
                ensurePapers();
                const annotationModel = new PapersView.AnnotationModel();
                const model = new PapersView.DocumentModel({
                    continuous: true,
                    sizing_mode: 1,
                    annotation_model: annotationModel,
                });
                const undo = new PapersView.UndoContext({document_model: model});
                const annotations = new PapersView.AnnotationsContext({
                    document_model: model,
                    undo_context: undo,
                });
                const search = new PapersView.SearchContext({document_model: model});
                const view = new PapersView.View({
                    model,
                    annotations_context: annotations,
                    search_context: search,
                });
                const job = PapersView.JobLoad.new();
                job.set_uri(GLib.filename_to_uri(file, null));
                this._pdfJob = job;
                job.connect('finished', finishedJob => {
                    if (this._pdfJob === finishedJob)
                        this._pdfJob = null;
                    if (generation !== this._generation || this.cancellable.is_cancelled())
                        return;
                    try {
                        const document = finishedJob.get_loaded_document();
                        finishedJob.is_succeeded();
                        model.set_document(document);
                    } catch (error) {
                        this._showMessage('Cannot preview', error.message);
                        this._afterLoad();
                        return;
                    }
                    this._addContent('pdf', new Gtk.ScrolledWindow({
                        vexpand: true,
                        hexpand: true,
                        propagate_natural_height: true,
                        propagate_natural_width: true,
                        child: view,
                    }));
                    this._afterLoad();
                });
                job.scheduler_push_job(PapersView.JobPriority.PRIORITY_NONE);
            } catch (error) {
                this._showMessage('Cannot preview', error.message);
                this._afterLoad();
            }
        }
    }

    stop() {
        this._stopTimer();
        this._playing = false;
        this._cancelActive();
        if (this._process) {
            try {
                this._process.force_exit();
            } catch (_error) {
                // Already exited.
            }
            this._process = null;
        }
    }

    cleanup() {
        this.stop();
        for (const name of ['image', 'text', 'pdf']) {
            const child = this._previewStack.get_child_by_name(name);
            if (child)
                this._previewStack.remove(child);
        }
    }
};
