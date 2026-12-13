#!/usr/bin/env python3

import tkinter as tk
from tkinter import ttk, filedialog, messagebox, simpledialog
from pathlib import Path
import subprocess
import sys
import threading
import re
import shutil


APP_NAME = "LukaUTE IDE"
BASE_DIR = Path(__file__).resolve().parent
COMPILER = BASE_DIR / "llnx.py"

IGNORED_DIRS = {
    ".git", "__pycache__", ".venv", "venv",
    "node_modules", ".idea", ".vscode"
}


class EditorTab:
    def __init__(self, path=None):
        self.path = Path(path).resolve() if path else None
        self.modified = False
        self.frame = None
        self.editor = None


class LukaUTEIDE:

    def __init__(self, root):
        self.root = root
        self.root.title(APP_NAME)
        self.root.geometry("1250x780")
        self.root.minsize(850, 550)

        self.project_dir = None
        self.tabs = []
        self.current_tab = None

        self.colors = {
            "background": "#1e1e1e",
            "panel": "#252526",
            "panel2": "#333333",
            "editor": "#1e1e1e",
            "foreground": "#d4d4d4",
            "muted": "#858585",
            "accent": "#007acc",
        }

        self.setup_style()
        self.create_menu()
        self.create_toolbar()
        self.create_layout()
        self.create_statusbar()
        self.bind_shortcuts()

        self.open_project(BASE_DIR)

    # ==================================================
    # STYLE
    # ==================================================

    def setup_style(self):
        self.root.configure(bg=self.colors["background"])

        style = ttk.Style()
        style.theme_use("clam")

        style.configure(
            "TFrame",
            background=self.colors["background"]
        )

        style.configure(
            "Panel.TFrame",
            background=self.colors["panel"]
        )

        style.configure(
            "TLabel",
            background=self.colors["background"],
            foreground=self.colors["foreground"]
        )

        style.configure(
            "Toolbar.TButton",
            background=self.colors["panel2"],
            foreground="white",
            padding=7
        )

        style.map(
            "Toolbar.TButton",
            background=[("active", self.colors["accent"])]
        )

        style.configure(
            "Treeview",
            background=self.colors["panel"],
            foreground=self.colors["foreground"],
            fieldbackground=self.colors["panel"],
            borderwidth=0,
            rowheight=25
        )

        style.map(
            "Treeview",
            background=[("selected", self.colors["accent"])],
            foreground=[("selected", "white")]
        )

        style.configure(
            "TNotebook",
            background=self.colors["background"],
            borderwidth=0
        )

        style.configure(
            "TNotebook.Tab",
            background=self.colors["panel"],
            foreground=self.colors["foreground"],
            padding=(12, 7)
        )

        style.map(
            "TNotebook.Tab",
            background=[("selected", self.colors["editor"])]
        )

    # ==================================================
    # MENU
    # ==================================================

    def create_menu(self):
        menu = tk.Menu(self.root)

        file_menu = tk.Menu(menu, tearoff=0)
        file_menu.add_command(
            label="New File",
            command=self.new_file,
            accelerator="Ctrl+N"
        )
        file_menu.add_command(
            label="Open File",
            command=self.open_file_dialog,
            accelerator="Ctrl+O"
        )
        file_menu.add_command(
            label="Open Project Folder",
            command=self.open_project_dialog
        )
        file_menu.add_separator()
        file_menu.add_command(
            label="Save",
            command=self.save_file,
            accelerator="Ctrl+S"
        )
        file_menu.add_command(
            label="Save As",
            command=self.save_file_as
        )
        file_menu.add_separator()
        file_menu.add_command(
            label="Close Tab",
            command=self.close_tab,
            accelerator="Ctrl+W"
        )
        file_menu.add_command(
            label="Close All Tabs",
            command=self.close_all_tabs
        )
        file_menu.add_command(
            label="Close Other Tabs",
            command=self.close_other_tabs
        )
        file_menu.add_separator()
        file_menu.add_command(
            label="Exit",
            command=self.exit_ide
        )

        project_menu = tk.Menu(menu, tearoff=0)
        project_menu.add_command(
            label="Refresh Explorer",
            command=self.refresh_explorer
        )
        project_menu.add_command(
            label="New File",
            command=self.create_project_file
        )
        project_menu.add_command(
            label="New Folder",
            command=self.create_project_folder
        )

        build_menu = tk.Menu(menu, tearoff=0)
        build_menu.add_command(
            label="Build",
            command=self.build,
            accelerator="F5"
        )
        build_menu.add_command(
            label="Run",
            command=self.run_program,
            accelerator="F6"
        )
        build_menu.add_command(
            label="Clear Output",
            command=self.clear_output
        )

        menu.add_cascade(label="File", menu=file_menu)
        menu.add_cascade(label="Project", menu=project_menu)
        menu.add_cascade(label="Build", menu=build_menu)

        self.root.config(menu=menu)

    # ==================================================
    # TOOLBAR
    # ==================================================

    def create_toolbar(self):
        toolbar = ttk.Frame(
            self.root,
            style="Panel.TFrame"
        )
        toolbar.pack(fill="x")

        buttons = [
            ("New", self.new_file),
            ("Open", self.open_file_dialog),
            ("Save", self.save_file),
            ("Open Project", self.open_project_dialog),
            ("Close Tab", self.close_tab),
            ("Build F5", self.build),
            ("Run F6", self.run_program),
        ]

        for label, command in buttons:
            ttk.Button(
                toolbar,
                text=label,
                command=command,
                style="Toolbar.TButton"
            ).pack(side="left", padx=3, pady=5)

    # ==================================================
    # MAIN LAYOUT
    # ==================================================

    def create_layout(self):
        self.main_pane = ttk.PanedWindow(
            self.root,
            orient="horizontal"
        )
        self.main_pane.pack(fill="both", expand=True)

        # Project Explorer

        self.explorer_frame = ttk.Frame(
            self.main_pane,
            style="Panel.TFrame",
            width=240
        )

        self.main_pane.add(
            self.explorer_frame,
            weight=1
        )

        tk.Label(
            self.explorer_frame,
            text="PROJECT EXPLORER",
            bg=self.colors["panel"],
            fg="white",
            anchor="w",
            padx=10,
            pady=10,
            font=("Arial", 9, "bold")
        ).pack(fill="x")

        self.project_label = tk.Label(
            self.explorer_frame,
            text="No project",
            bg=self.colors["panel"],
            fg=self.colors["muted"],
            anchor="w",
            padx=10
        )
        self.project_label.pack(fill="x", pady=5)

        tree_frame = tk.Frame(
            self.explorer_frame,
            bg=self.colors["panel"]
        )
        tree_frame.pack(fill="both", expand=True)

        self.tree = ttk.Treeview(
            tree_frame,
            show="tree",
            selectmode="browse"
        )

        tree_scroll = ttk.Scrollbar(
            tree_frame,
            orient="vertical",
            command=self.tree.yview
        )

        self.tree.configure(
            yscrollcommand=tree_scroll.set
        )

        self.tree.pack(
            side="left",
            fill="both",
            expand=True
        )
        tree_scroll.pack(side="right", fill="y")

        self.tree.bind(
            "<Double-1>",
            self.on_tree_double_click
        )
        self.tree.bind(
            "<Button-3>",
            self.explorer_context_menu
        )

        # Editor and output

        self.right_pane = ttk.PanedWindow(
            self.main_pane,
            orient="vertical"
        )

        self.main_pane.add(
            self.right_pane,
            weight=5
        )

        self.editor_area = ttk.Frame(
            self.right_pane
        )

        self.right_pane.add(
            self.editor_area,
            weight=4
        )

        self.notebook = ttk.Notebook(
            self.editor_area
        )
        self.notebook.pack(
            fill="both",
            expand=True
        )

        self.notebook.bind(
            "<<NotebookTabChanged>>",
            self.on_tab_changed
        )

        # Middle-click to close a tab

        self.notebook.bind(
            "<Button-2>",
            self.on_middle_click_tab
        )

        # Right-click tab menu

        self.notebook.bind(
            "<Button-3>",
            self.tab_context_menu
        )

        # Output

        self.output_frame = ttk.Frame(
            self.right_pane,
            style="Panel.TFrame"
        )

        self.right_pane.add(
            self.output_frame,
            weight=1
        )

        tk.Label(
            self.output_frame,
            text="BUILD OUTPUT",
            bg=self.colors["panel"],
            fg="white",
            anchor="w",
            padx=10,
            pady=7,
            font=("Arial", 9, "bold")
        ).pack(fill="x")

        self.output = tk.Text(
            self.output_frame,
            height=8,
            bg="#181818",
            fg="#cccccc",
            insertbackground="white",
            font=("Consolas", 10),
            relief="flat",
            wrap="word",
            state="disabled"
        )

        self.output.pack(
            fill="both",
            expand=True
        )

        self.output.tag_configure(
            "success",
            foreground="#4caf50"
        )
        self.output.tag_configure(
            "error",
            foreground="#f44747"
        )
        self.output.tag_configure(
            "info",
            foreground="#569cd6"
        )

    # ==================================================
    # STATUS BAR
    # ==================================================

    def create_statusbar(self):
        self.status = tk.StringVar(value="Ready")

        tk.Label(
            self.root,
            textvariable=self.status,
            bg=self.colors["accent"],
            fg="white",
            anchor="w",
            padx=10,
            pady=4
        ).pack(fill="x", side="bottom")

    # ==================================================
    # SHORTCUTS
    # ==================================================

    def bind_shortcuts(self):
        self.root.bind(
            "<Control-n>",
            lambda e: self.new_file()
        )
        self.root.bind(
            "<Control-o>",
            lambda e: self.open_file_dialog()
        )
        self.root.bind(
            "<Control-s>",
            lambda e: self.save_file()
        )
        self.root.bind(
            "<Control-w>",
            lambda e: self.close_tab()
        )
        self.root.bind(
            "<Control-Shift-W>",
            lambda e: self.close_all_tabs()
        )
        self.root.bind(
            "<F5>",
            lambda e: self.build()
        )
        self.root.bind(
            "<F6>",
            lambda e: self.run_program()
        )

    # ==================================================
    # PROJECT EXPLORER
    # ==================================================

    def open_project_dialog(self):
        folder = filedialog.askdirectory(
            title="Open LukaUTE Project"
        )

        if folder:
            self.open_project(Path(folder))

    def open_project(self, folder):
        folder = Path(folder).resolve()

        if not folder.is_dir():
            messagebox.showerror(
                "Project Error",
                "Folder does not exist."
            )
            return

        self.project_dir = folder

        self.project_label.config(
            text=folder.name
        )

        self.root.title(
            f"{APP_NAME} - {folder.name}"
        )

        self.refresh_explorer()

        self.status.set(
            f"Project: {folder}"
        )

    def refresh_explorer(self):
        self.tree.delete(
            *self.tree.get_children()
        )

        if not self.project_dir:
            return

        root_node = self.tree.insert(
            "",
            "end",
            text=f"📁 {self.project_dir.name}",
            open=True,
            values=(str(self.project_dir), "directory")
        )

        self.add_directory_contents(
            root_node,
            self.project_dir
        )

    def add_directory_contents(self, parent, directory):
        try:
            entries = sorted(
                directory.iterdir(),
                key=lambda p: (
                    not p.is_dir(),
                    p.name.lower()
                )
            )
        except PermissionError:
            return

        for path in entries:
            if path.name in IGNORED_DIRS:
                continue

            if path.name.startswith("."):
                continue

            if path.is_dir():
                node = self.tree.insert(
                    parent,
                    "end",
                    text=f"📁 {path.name}",
                    values=(str(path), "directory")
                )

                self.add_directory_contents(
                    node,
                    path
                )
            else:
                self.tree.insert(
                    parent,
                    "end",
                    text=f"📄 {path.name}",
                    values=(str(path), "file")
                )

    def on_tree_double_click(self, event):
        item = self.tree.focus()

        if not item:
            return

        values = self.tree.item(
            item,
            "values"
        )

        if not values:
            return

        path = Path(values[0])

        if path.is_file():
            self.open_file(path)

    def get_selected_path(self):
        item = self.tree.focus()

        if not item:
            return self.project_dir

        values = self.tree.item(
            item,
            "values"
        )

        if values:
            return Path(values[0])

        return self.project_dir

    def explorer_context_menu(self, event):
        item = self.tree.identify_row(event.y)

        if item:
            self.tree.selection_set(item)
            self.tree.focus(item)

        menu = tk.Menu(
            self.root,
            tearoff=0
        )

        menu.add_command(
            label="New File",
            command=self.create_project_file
        )
        menu.add_command(
            label="New Folder",
            command=self.create_project_folder
        )
        menu.add_separator()
        menu.add_command(
            label="Rename",
            command=self.rename_project_item
        )
        menu.add_command(
            label="Delete",
            command=self.delete_project_item
        )
        menu.add_separator()
        menu.add_command(
            label="Refresh",
            command=self.refresh_explorer
        )

        menu.tk_popup(
            event.x_root,
            event.y_root
        )

    def create_project_file(self):
        if not self.project_dir:
            return

        selected = self.get_selected_path()

        folder = (
            selected
            if selected.is_dir()
            else selected.parent
        )

        name = simpledialog.askstring(
            "New File",
            "File name:"
        )

        if not name:
            return

        path = folder / name

        try:
            path.parent.mkdir(
                parents=True,
                exist_ok=True
            )
            path.write_text(
                "",
                encoding="utf-8"
            )

            self.refresh_explorer()
            self.open_file(path)

        except OSError as error:
            messagebox.showerror(
                "Error",
                str(error)
            )

    def create_project_folder(self):
        if not self.project_dir:
            return

        selected = self.get_selected_path()

        folder = (
            selected
            if selected.is_dir()
            else selected.parent
        )

        name = simpledialog.askstring(
            "New Folder",
            "Folder name:"
        )

        if not name:
            return

        try:
            (folder / name).mkdir()
            self.refresh_explorer()

        except OSError as error:
            messagebox.showerror(
                "Error",
                str(error)
            )

    def rename_project_item(self):
        path = self.get_selected_path()

        if not path or path == self.project_dir:
            return

        name = simpledialog.askstring(
            "Rename",
            "New name:",
            initialvalue=path.name
        )

        if not name:
            return

        new_path = path.with_name(name)

        try:
            path.rename(new_path)

            for tab in self.tabs:
                if tab.path and (
                    tab.path == path
                    or path in tab.path.parents
                ):
                    relative = tab.path.relative_to(path)
                    tab.path = new_path / relative

            self.update_tab_titles()
            self.refresh_explorer()

        except OSError as error:
            messagebox.showerror(
                "Rename Error",
                str(error)
            )

    def delete_project_item(self):
        path = self.get_selected_path()

        if not path or path == self.project_dir:
            return

        if not messagebox.askyesno(
            "Delete",
            f"Delete this item?\n\n{path}"
        ):
            return

        try:
            if path.is_dir():
                shutil.rmtree(path)
            else:
                path.unlink()

            # Close tabs belonging to the deleted path.
            for tab in list(self.tabs):
                if tab.path and (
                    tab.path == path
                    or path in tab.path.parents
                ):
                    self.close_specific_tab(tab, force=True)

            self.refresh_explorer()

        except OSError as error:
            messagebox.showerror(
                "Delete Error",
                str(error)
            )

    # ==================================================
    # EDITOR
    # ==================================================

    def new_file(self):
        self.open_file(None)

    def open_file_dialog(self):
        filename = filedialog.askopenfilename(
            title="Open Source File",
            filetypes=[
                ("Source files", "*.cpp *.c *.h *.hpp *.py"),
                ("All files", "*.*")
            ]
        )

        if filename:
            self.open_file(Path(filename))

    def open_file(self, path):
        if path:
            path = Path(path).resolve()

            # Don't open the same file twice.
            for tab in self.tabs:
                if tab.path == path:
                    self.notebook.select(tab.frame)
                    return

            try:
                content = path.read_text(
                    encoding="utf-8"
                )
            except (OSError, UnicodeError) as error:
                messagebox.showerror(
                    "Open Error",
                    str(error)
                )
                return
        else:
            content = ""

        tab = EditorTab(path)

        tab.frame = ttk.Frame(
            self.notebook
        )

        editor = tk.Text(
            tab.frame,
            bg=self.colors["editor"],
            fg=self.colors["foreground"],
            insertbackground="white",
            selectbackground="#264f78",
            font=("Consolas", 12),
            undo=True,
            wrap="none",
            padx=10,
            pady=10,
            relief="flat",
            tabs=("4c",)
        )

        vertical = ttk.Scrollbar(
            tab.frame,
            orient="vertical",
            command=editor.yview
        )

        horizontal = ttk.Scrollbar(
            tab.frame,
            orient="horizontal",
            command=editor.xview
        )

        editor.configure(
            yscrollcommand=vertical.set,
            xscrollcommand=horizontal.set
        )

        editor.grid(
            row=0,
            column=0,
            sticky="nsew"
        )
        vertical.grid(
            row=0,
            column=1,
            sticky="ns"
        )
        horizontal.grid(
            row=1,
            column=0,
            sticky="ew"
        )

        tab.frame.rowconfigure(
            0,
            weight=1
        )
        tab.frame.columnconfigure(
            0,
            weight=1
        )

        editor.insert(
            "1.0",
            content
        )

        tab.editor = editor

        self.tabs.append(tab)

        title = path.name if path else "Untitled"

        self.notebook.add(
            tab.frame,
            text=title
        )

        self.notebook.select(
            tab.frame
        )

        editor.bind(
            "<KeyRelease>",
            lambda e, t=tab: self.on_editor_change(t)
        )

        editor.bind(
            "<ButtonRelease>",
            lambda e: self.update_cursor_status()
        )

        self.apply_syntax_highlighting(tab)

        self.current_tab = tab

        self.status.set(
            f"Opened: {title}"
        )

    # ==================================================
    # CLOSE TABS
    # ==================================================

    def get_current_tab(self):
        selected = self.notebook.select()

        if not selected:
            return None

        for tab in self.tabs:
            if str(tab.frame) == selected:
                return tab

        return None

    def on_tab_changed(self, event=None):
        self.current_tab = self.get_current_tab()
        self.update_cursor_status()

    def close_tab(self):
        tab = self.get_current_tab()

        if tab:
            self.close_specific_tab(tab)

    def close_specific_tab(self, tab, force=False):
        if tab not in self.tabs:
            return True

        if tab.modified and not force:
            answer = messagebox.askyesnocancel(
                "Unsaved Changes",
                f"Save changes to {tab.path.name if tab.path else 'Untitled'}?"
            )

            if answer is None:
                return False

            if answer:
                if not self.save_specific_tab(tab):
                    return False

        try:
            self.notebook.forget(tab.frame)
        except tk.TclError:
            pass

        if tab in self.tabs:
            self.tabs.remove(tab)

        if self.current_tab is tab:
            self.current_tab = None

        self.current_tab = self.get_current_tab()
        self.update_cursor_status()

        return True

    def close_all_tabs(self):
        for tab in list(self.tabs):
            if not self.close_specific_tab(tab):
                return

    def close_other_tabs(self):
        current = self.get_current_tab()

        if not current:
            return

        for tab in list(self.tabs):
            if tab is not current:
                if not self.close_specific_tab(tab):
                    return

        self.notebook.select(current.frame)

    def on_middle_click_tab(self, event):
        element = self.notebook.identify(
            event.x,
            event.y
        )

        if "label" not in element:
            return

        tab_id = self.notebook.index(
            f"@{event.x},{event.y}"
        )

        frame = self.notebook.tabs()[tab_id]

        for tab in list(self.tabs):
            if str(tab.frame) == frame:
                self.close_specific_tab(tab)
                break

    def tab_context_menu(self, event):
        try:
            tab_id = self.notebook.index(
                f"@{event.x},{event.y}"
            )
        except tk.TclError:
            return

        frame = self.notebook.tabs()[tab_id]

        clicked_tab = None

        for tab in self.tabs:
            if str(tab.frame) == frame:
                clicked_tab = tab
                break

        if not clicked_tab:
            return

        self.notebook.select(clicked_tab.frame)

        menu = tk.Menu(
            self.root,
            tearoff=0
        )

        menu.add_command(
            label="Close",
            command=lambda: self.close_specific_tab(clicked_tab)
        )

        menu.add_command(
            label="Close Other Tabs",
            command=self.close_other_tabs
        )

        menu.add_command(
            label="Close All Tabs",
            command=self.close_all_tabs
        )

        menu.add_separator()

        menu.add_command(
            label="Save",
            command=lambda: self.save_specific_tab(clicked_tab)
        )

        menu.tk_popup(
            event.x_root,
            event.y_root
        )

    def exit_ide(self):
        self.close_all_tabs()

        if self.tabs:
            return

        self.root.destroy()

    # ==================================================
    # SAVE
    # ==================================================

    def save_specific_tab(self, tab):
        if not tab.path:
            filename = filedialog.asksaveasfilename(
                title="Save File",
                defaultextension=".cpp",
                filetypes=[
                    ("C++ source", "*.cpp"),
                    ("C source", "*.c"),
                    ("All files", "*.*")
                ]
            )

            if not filename:
                return False

            tab.path = Path(filename).resolve()

        try:
            content = tab.editor.get(
                "1.0",
                "end-1c"
            )

            tab.path.write_text(
                content,
                encoding="utf-8"
            )

            tab.modified = False

            self.update_tab_titles()
            self.refresh_explorer()

            self.status.set(
                f"Saved: {tab.path.name}"
            )

            return True

        except OSError as error:
            messagebox.showerror(
                "Save Error",
                str(error)
            )
            return False

    def save_file(self):
        tab = self.get_current_tab()

        if tab:
            self.save_specific_tab(tab)

    def save_file_as(self):
        tab = self.get_current_tab()

        if not tab:
            return

        filename = filedialog.asksaveasfilename(
            title="Save File",
            defaultextension=".cpp"
        )

        if filename:
            tab.path = Path(filename).resolve()
            self.save_specific_tab(tab)

    # ==================================================
    # SYNTAX HIGHLIGHTING
    # ==================================================

    def on_editor_change(self, tab):
        tab.modified = True

        self.update_tab_titles()
        self.apply_syntax_highlighting(tab)
        self.update_cursor_status()

    def update_tab_titles(self):
        for tab in self.tabs:
            title = (
                tab.path.name
                if tab.path
                else "Untitled"
            )

            if tab.modified:
                title += " ●"

            try:
                self.notebook.tab(
                    tab.frame,
                    text=title
                )
            except tk.TclError:
                pass

    def apply_syntax_highlighting(self, tab):
        editor = tab.editor

        tags = [
            "keyword",
            "string",
            "comment",
            "number",
            "function"
        ]

        for tag in tags:
            editor.tag_remove(
                tag,
                "1.0",
                "end"
            )

        editor.tag_configure(
            "keyword",
            foreground="#569cd6"
        )
        editor.tag_configure(
            "string",
            foreground="#ce9178"
        )
        editor.tag_configure(
            "comment",
            foreground="#6a9955"
        )
        editor.tag_configure(
            "number",
            foreground="#b5cea8"
        )
        editor.tag_configure(
            "function",
            foreground="#dcdcaa"
        )

        text = editor.get(
            "1.0",
            "end-1c"
        )

        patterns = {
            "keyword": r"\b(int|void|return|if|else|while|for|class|public|private|true|false|auto|Window|Label|Button|print|text|clear|onClick)\b",
            "string": r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'',
            "comment": r"//.*|/\*[\s\S]*?\*/",
            "number": r"\b\d+(?:\.\d+)?\b",
            "function": r"\b[A-Za-z_]\w*(?=\s*\()"
        }

        for tag, pattern in patterns.items():
            for match in re.finditer(
                pattern,
                text
            ):
                start = f"1.0+{match.start()}c"
                end = f"1.0+{match.end()}c"

                editor.tag_add(
                    tag,
                    start,
                    end
                )

        editor.tag_raise("comment")
        editor.tag_raise("string")

    # ==================================================
    # BUILD
    # ==================================================

    def build(self):
        tab = self.get_current_tab()

        if not tab:
            messagebox.showwarning(
                "Build",
                "Open a source file first."
            )
            return

        if not tab.path:
            if not self.save_specific_tab(tab):
                return

        if not self.save_specific_tab(tab):
            return

        if not COMPILER.exists():
            self.write_output(
                f"Compiler not found: {COMPILER}\n",
                "error"
            )
            return

        output_file = tab.path.with_suffix(".lnx")

        self.clear_output()

        self.write_output(
            "Building LukaUTE application...\n",
            "info"
        )

        self.status.set("Building...")

        def worker():
            try:
                result = subprocess.run(
                    [
                        sys.executable,
                        str(COMPILER),
                        str(tab.path),
                        "-o",
                        str(output_file)
                    ],
                    capture_output=True,
                    text=True,
                    cwd=str(BASE_DIR)
                )

                self.root.after(
                    0,
                    lambda: self.finish_build(
                        result,
                        output_file
                    )
                )

            except Exception as error:
                self.root.after(
                    0,
                    lambda err=str(error): self.build_failed(err)
                )

        threading.Thread(
            target=worker,
            daemon=True
        ).start()

    def finish_build(self, result, output_file):
        if result.stdout:
            self.write_output(result.stdout)

        if result.stderr:
            self.write_output(
                result.stderr,
                "error"
            )

        if result.returncode == 0:
            self.write_output(
                f"\nBuild successful!\nLNX program: {output_file}\n",
                "success"
            )

            self.status.set("Build successful")
        else:
            self.write_output(
                f"\nBuild failed. Exit code: {result.returncode}\n",
                "error"
            )

            self.status.set("Build failed")

        self.refresh_explorer()

    def build_failed(self, error):
        self.write_output(
            f"Build error: {error}\n",
            "error"
        )

        self.status.set("Build failed")

    # ==================================================
    # RUN
    # ==================================================

    def run_program(self):
        tab = self.get_current_tab()

        if not tab or not tab.path:
            messagebox.showwarning(
                "Run",
                "Open and save a source file first."
            )
            return

        output_file = tab.path.with_suffix(".lnx")

        if not output_file.exists():
            messagebox.showinfo(
                "Run",
                "Build the program first."
            )
            return

        possible_vms = [
            BASE_DIR / "lnx",
            BASE_DIR / "lnx.exe",
            BASE_DIR / "build" / "lnx",
            BASE_DIR / "build" / "lnx.exe"
        ]

        vm = next(
            (p for p in possible_vms if p.is_file()),
            None
        )

        if vm is None:
            messagebox.showinfo(
                "LukaUTE VM",
                "LNX program built successfully.\n\n"
                "Place your LNX VM executable named 'lnx' "
                "next to main.py or inside the build folder.\n\n"
                "The VM command-line arguments may need "
                "adjustment for your lnx.c implementation."
            )
            return

        self.write_output(
            f"\nStarting LNX program: {output_file}\n",
            "info"
        )

        def worker():
            try:
                result = subprocess.run(
                    [str(vm), str(output_file)],
                    capture_output=True,
                    text=True,
                    cwd=str(BASE_DIR)
                )

                self.root.after(
                    0,
                    lambda: self.show_run_result(result)
                )

            except Exception as error:
                self.root.after(
                    0,
                    lambda err=str(error): self.write_output(
                        f"Run error: {err}\n",
                        "error"
                    )
                )

        threading.Thread(
            target=worker,
            daemon=True
        ).start()

    def show_run_result(self, result):
        if result.stdout:
            self.write_output(result.stdout)

        if result.stderr:
            self.write_output(
                result.stderr,
                "error"
            )

        self.write_output(
            f"\nProgram exited with code {result.returncode}\n",
            "success" if result.returncode == 0 else "error"
        )

    # ==================================================
    # OUTPUT
    # ==================================================

    def write_output(self, text, tag=None):
        self.output.configure(
            state="normal"
        )

        if tag:
            self.output.insert(
                "end",
                text,
                tag
            )
        else:
            self.output.insert(
                "end",
                text
            )

        self.output.see("end")

        self.output.configure(
            state="disabled"
        )

    def clear_output(self):
        self.output.configure(
            state="normal"
        )

        self.output.delete(
            "1.0",
            "end"
        )

        self.output.configure(
            state="disabled"
        )

    # ==================================================
    # STATUS
    # ==================================================

    def update_cursor_status(self):
        tab = self.get_current_tab()

        if not tab:
            self.status.set("Ready")
            return

        try:
            line, column = tab.editor.index(
                "insert"
            ).split(".")

            self.status.set(
                f"Line {line}, Column {int(column) + 1}"
            )

        except Exception:
            pass


def main():
    root = tk.Tk()
    app = LukaUTEIDE(root)

    root.protocol(
        "WM_DELETE_WINDOW",
        app.exit_ide
    )

    root.mainloop()


if __name__ == "__main__":
    main()
