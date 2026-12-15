"""The RC Menu window: its tabs, buttons, settings, the background watcher (ui/watcher.py), Escape and Reload."""
import csv
import json
import os
import re
import subprocess
import tkinter as tk
from queue import Empty, Queue
from time import monotonic, sleep, strftime
from threading import Event, Thread
from tkinter import ttk

from rc_add_lead import parse, save_notes
from rc_auto_add import LIVE
from rc_debug import status
from ui.actions import action_command, log_line, read_updates
from ui.building import BuildingTab
from ui.watcher import Watcher
from ui.config import (ACTIONS, COUNTDOWN_RANGE, ESCAPE_SECONDS, KEPT, LEADS, MENU_SCRIPT, PYTHON, SCRIPTS, STOP_LABELS,
                       load_settings, save_setting)
from ui.leads import latest_lead_record, lead_name


def circle_indicator(parent, selected):
    image = tk.PhotoImage(master=parent, width=16, height=16)
    fill = '#1e40af' if selected else '#64748b'
    for y in range(16):
        for x in range(16):
            distance = (x - 7.5) ** 2 + (y - 7.5) ** 2
            if 26 <= distance <= 40 or (selected and distance <= 9):
                image.put(fill, (x, y))
    return image


class Menu(BuildingTab):
    def __init__(self, root):
        self.root = root
        self.processes = {}
        root.title('RC Menu')
        root.resizable(False, False)
        # The menu runs without a console, so an error in a button or timer would vanish. Put it in the menu's log.
        root.report_callback_exception = lambda kind, error, trace: log_line(
            'RC Menu', 'error: ' + ''.join(__import__('traceback').format_exception(kind, error, trace)))

        # Clicking anything that is not a text field takes the typing cursor out of the field it was in,
        # instead of leaving it blinking there (Tk's buttons, labels and empty space never take the focus).
        root.bind_all('<Button-1>', self.click_away, add='+')

        style = ttk.Style(root)
        style.configure('Menu.TButton', padding=(12, 8), font=('Segoe UI', 10, 'bold'))
        panel = ttk.Frame(root, padding=20)
        panel.grid(sticky='nsew')
        panel.columnconfigure(0, weight=1)

        ttk.Label(panel, text='RC Menu', font=('Segoe UI', 20, 'bold')).grid(sticky='w', pady=(0, 10))

        tabs = ttk.Notebook(panel)
        tabs.grid(sticky='ew')
        self.buttons = {}
        self.messages = {}
        self.leads_snapshot = None
        self.latest_lead = None
        self.lead_records = []
        self.live_stamp = None
        self.live_seen = None  # The live customer already shown before a Reload.
        self.latest_lead_text = 'No leads added yet.'
        self.note_window = None
        self.auto_summary = tk.StringVar(root)
        main_actions = ('auto', 'active', 'voicemail', 'forcedrop', 'dial')
        for tab_name, actions in (('Main', main_actions),):
            tab = ttk.Frame(tabs, padding=(12, 12, 12, 2))
            tab.columnconfigure(0, weight=1)
            tabs.add(tab, text=tab_name)
            for action in actions:
                label, description, _, _ = ACTIONS[action]
                parent = tab
                if action == 'auto':
                    parent = ttk.Frame(tab)
                    parent.grid(sticky='ew')
                    parent.columnconfigure((0, 1), weight=1, uniform='auto_actions')
                    self.note_button = ttk.Button(parent, text='Add/edit notes', style='Menu.TButton',
                                                  command=self.open_note)
                    self.note_button.grid(row=0, column=1, sticky='ew', padx=(3, 0))
                button = ttk.Button(parent, text=label, style='Menu.TButton',
                                    command=lambda key=action: self.launch(key, *(('--countdown', str(self.countdown)) if key == 'dial' else ())))
                if action == 'auto':
                    button.grid(row=0, column=0, sticky='ew', padx=(0, 3))
                else:
                    button.grid(sticky='ew')
                self.buttons[action] = button
                self.messages[action] = tk.StringVar(root, value=description)
                caption = self.auto_summary if action == 'auto' else self.messages[action]
                ttk.Label(tab, textvariable=caption, wraplength=450).grid(
                    sticky='w', pady=(3, 10))
        self.tabs = tabs
        self.add_building_tab(tabs)

        settings_tab = ttk.Frame(tabs, padding=12)
        tabs.add(settings_tab, text='Settings')
        saved = load_settings()
        self.settings = {key: tk.BooleanVar(root, value=value) for key, value in saved.items() if isinstance(value, bool)}
        self.countdown = saved['countdown_seconds']
        # What the Settings page shows. Nothing uses these until Apply.
        self.pending = {key: tk.BooleanVar(root, value=value.get()) for key, value in self.settings.items()}
        self.settings_message = tk.StringVar(root)
        self.circle_images = (circle_indicator(root, False), circle_indicator(root, True))
        # Where RingCentral runs: every action (buttons, headset, Drop voicemail, Skip Canadian leads, countdown)
        # connects to that one. Saved as use_edge.
        where = ttk.Frame(settings_tab)
        where.grid(sticky='w', pady=(0, 8))
        ttk.Label(where, text='RingCentral is in:').pack(side='left', padx=(0, 10))
        for text_, value in (('Desktop app', False), ('Edge', True)):
            ttk.Radiobutton(where, text=text_, value=value, variable=self.pending['use_edge'],
                            command=self.settings_changed).pack(side='left', padx=(0, 12))
        for key, label in (('hide_terminals', 'Hide terminals'),
                           ('auto_detect_always_on', 'Keep Auto-detect leads on'),
                           ('mic_drops_voicemail', 'Headset or Ctrl+Shift+Alt drops voicemail'),
                           ('text_after_voicemail', 'Send text after voicemail drop'),
                           ('skip_canada', 'Skip Canadian leads'),
                           ('logging', 'Enable logging'),
                           ('safe_mode', 'Safe mode')):
            # Plain Tk checkbutton showing only the circle images: ttk drew a stray line under its indicator.
            background = style.lookup('TFrame', 'background') or root.cget('background')
            checkbox = tk.Checkbutton(
                settings_tab, text=' ' + label, font='TkDefaultFont', variable=self.pending[key], command=self.settings_changed,
                image=self.circle_images[0], selectimage=self.circle_images[1], compound='left',
                indicatoron=False, relief='flat', offrelief='flat', overrelief='flat', bd=0,
                highlightthickness=0, padx=0, pady=0, cursor='hand2',
                background=background, activebackground=background, selectcolor=background,
            )
            checkbox.grid(sticky='w', pady=(0, 6))
        self.canada_status = tk.StringVar(root, value='')
        ttk.Label(settings_tab, textvariable=self.canada_status, foreground='#64748b', wraplength=450).grid(sticky='w', padx=(22, 0), pady=(0, 6))
        timer = ttk.Frame(settings_tab)
        timer.grid(sticky='w', pady=(6, 0))
        ttk.Label(timer, text='Start dialing countdown (seconds)').pack(side='left', padx=(0, 8))
        self.countdown_text = tk.StringVar(root, value=str(self.countdown))
        box = ttk.Spinbox(timer, from_=COUNTDOWN_RANGE[0], to=COUNTDOWN_RANGE[1], width=4, textvariable=self.countdown_text)
        box.pack(side='left')
        self.countdown_text.trace_add('write', lambda *_: self.settings_changed())
        box.bind('<Return>', lambda event: self.apply_settings())
        ttk.Label(settings_tab, textvariable=self.settings_message).grid(sticky='w', pady=(6, 0))
        self.apply_button = ttk.Button(settings_tab, text='Apply', style='Menu.TButton', command=self.apply_settings)
        settings_tab.rowconfigure(20, weight=1)  # Pushes Apply to the bottom.
        settings_tab.columnconfigure(0, weight=1)
        self.apply_button.grid(row=21, sticky='ew', pady=(6, 0))
        self.apply_button.state(['disabled'])
        tabs.enable_traversal()

        ttk.Separator(panel).grid(sticky='ew', pady=(4, 10))
        self.debugger = tk.StringVar(root)
        ttk.Label(panel, textvariable=self.debugger, wraplength=490, width=65).grid(sticky='w')

        footer = ttk.Frame(panel)
        footer.grid(sticky='ew', pady=(6, 0))
        self.refresh_button = ttk.Button(footer, text='Reload', command=self.refresh_all)
        self.refresh_button.pack(side='left')
        ttk.Button(footer, text='Quit', command=root.destroy).pack(side='right')
        self.refresh()
        self.escape_quit = Event()
        Thread(target=self.watch_escape, daemon=True).start()
        self.root.after(50, self.check_escape)
        from rc_headset_play import HeadsetPlay
        try:
            self.headset_play = HeadsetPlay(root, self.headset_pressed)
        except OSError as error:
            log_line('Headset', f'listening is off: {error}')
        # One background watcher, with one RingCentral connection, for everything that runs all the time:
        # Auto-detect leads, Skip Canadian leads, the Go active status and the countdown (ui/watcher.py).
        # Its thread reads these plain values, never the Tk variables.
        self.auto_running = False
        self.canada_running = self.settings['skip_canada'].get()
        self.watcher_updates, self.watcher_stop = Queue(), Event()
        self.watcher = Watcher(auto_on=lambda: self.auto_running, canada_on=lambda: self.canada_running,
                               countdown=lambda: self.countdown, leads_path=LEADS,
                               auto_report=lambda text: self.watcher_updates.put(('auto', text)),
                               canada_report=lambda text: self.watcher_updates.put(('canada', text)))
        Thread(target=self.watcher.run, args=(self.watcher_stop.is_set,), daemon=True).start()
        if self.settings['auto_detect_always_on'].get():
            self.set_auto(True)
        self.root.after(300, self.show_watcher_updates)
        self.root.after(500, self.show_active)
        self.refresh_latest_lead()
        self.restarting = False
        self.restore()

    def headset_pressed(self):
        log_line('Headset', 'button pressed')
        if self.settings['mic_drops_voicemail'].get():
            # Same as clicking Drop voicemail, but a second press while it runs does not cancel it.
            if 'voicemail' not in self.processes:
                self.launch('voicemail')
        # Setting off: the headset button does nothing.

    def refresh_latest_lead(self):
        try:
            stat = LEADS.stat()
            snapshot = stat.st_mtime_ns, stat.st_size
            if snapshot != self.leads_snapshot:
                self.lead_records = parse(LEADS.read_bytes())
                self.latest_lead, added = latest_lead_record(self.lead_records)
                self.latest_lead_text = 'No leads added yet.'
                if self.latest_lead is not None:
                    stamp = added.astimezone().strftime('%b %d, %Y %I:%M:%S %p') if added else 'add time unavailable'
                    self.latest_lead_text = f'Last added lead · {lead_name(self.latest_lead)} · {stamp}'
                self.leads_snapshot = snapshot
        except FileNotFoundError:
            self.latest_lead = None
            self.lead_records = []
            self.latest_lead_text = 'Leads file not found.'
            self.leads_snapshot = None
        except (OSError, ValueError, csv.Error):
            pass  # A concurrent edit can make the file temporarily unreadable.
        notice = self.messages['auto'].get()
        if notice.startswith(('Waiting for ', 'Cannot write ', 'Could not start ', 'Action failed ', 'Stopped:')):
            self.auto_summary.set(f'{self.latest_lead_text}\n{notice}')
        else:
            self.auto_summary.set(self.latest_lead_text)
        self.note_button.state(['disabled' if self.latest_lead is None else '!disabled'])
        self.refresh_live_customer()
        self.root.after(500, self.refresh_latest_lead)

    def open_note(self):
        if self.note_window is not None and self.note_window.winfo_exists():
            self.note_window.lift()
            return
        lead = self.latest_lead
        if lead is None:
            return
        window = self.note_window = tk.Toplevel(self.root)
        window.title('Add/edit notes')
        window.transient(self.root)
        window.resizable(False, False)
        panel = ttk.Frame(window, padding=12)
        panel.grid(sticky='nsew')
        ttk.Label(panel, text=lead_name(lead), wraplength=350).grid(sticky='w', pady=(0, 6))
        entry = tk.Text(panel, width=44, height=5, wrap='word')
        entry.grid(sticky='ew')
        entry.insert('1.0', lead['notes'])
        message = tk.StringVar(window)
        ttk.Label(panel, textvariable=message, wraplength=350).grid(sticky='w')

        def finish(result):
            try:
                error = result.get_nowait()
            except Empty:
                window.after(100, finish, result)
                return
            if error:
                message.set(error)
                save.state(['!disabled'])
                window.protocol('WM_DELETE_WINDOW', window.destroy)
            else:
                window.destroy()

        def save_note():
            notes = entry.get('1.0', 'end-1c')
            save.state(['disabled'])
            message.set('Saving…')
            window.protocol('WM_DELETE_WINDOW', lambda: None)
            result = Queue()

            def write_note():
                try:
                    save_notes(LEADS, lead, notes)
                except PermissionError:
                    result.put('The CSV is locked. Close it in Excel and try Save again.')
                except (OSError, ValueError, csv.Error) as error:
                    result.put(f'Could not save note. {error}')
                else:
                    result.put(None)

            Thread(target=write_note, daemon=True).start()
            finish(result)

        save = ttk.Button(panel, text='Save', command=save_note)
        save.grid(sticky='e', pady=(6, 0))
        entry.focus_set()

    def settings_changed(self):
        changed = (any(value.get() != self.settings[key].get() for key, value in self.pending.items())
                   or self.countdown_text.get().strip() != str(self.countdown))
        self.apply_button.state(['!disabled' if changed else 'disabled'])
        self.settings_message.set('Not applied yet.' if changed else '')

    def apply_settings(self):
        text = self.countdown_text.get().strip()
        low, high = COUNTDOWN_RANGE
        if not re.fullmatch('[0-9]{1,2}', text) or not low <= int(text) <= high:
            self.settings_message.set(f'The countdown must be {low} to {high} seconds. Nothing was applied.')
            return
        if int(text) != self.countdown:
            try:
                save_setting('countdown_seconds', int(text))
            except OSError:
                self.settings_message.set('Could not save the settings.')
                return
            self.countdown = int(text)
        for key, value in self.pending.items():
            if value.get() != self.settings[key].get():
                self.settings[key].set(value.get())
                self.update_setting(key)
                if self.settings_message.get():
                    return  # Could not be saved.
        self.apply_button.state(['disabled'])
        self.settings_message.set('Applied.')

    def update_setting(self, key):
        variable = self.settings[key]
        enabled = variable.get()
        try:
            save_setting(key, enabled)
        except OSError:
            variable.set(not enabled)
            self.pending[key].set(not enabled)
            self.settings_message.set('Could not save the setting.')
            return
        self.pending[key].set(enabled)  # It can also be changed by the Auto-detect button.
        self.settings_message.set('')
        if key == 'auto_detect_always_on' and enabled != self.auto_running:
            self.set_auto(enabled)
        if key == 'skip_canada':
            self.canada_running = enabled
        if key == 'use_edge':
            self.refresh()  # Look up the other program's port and show which one is connected.

    def show_active(self):
        """Gray out Go active while already active. While it runs, launch and check_action handle the button."""
        if 'active' not in self.processes:
            button = self.buttons['active']
            active = self.watcher.active
            if button.instate(['disabled']) != active:
                button.state(['disabled' if active else '!disabled'])
                self.messages['active'].set('Already active.' if active else ACTIONS['active'][1])
        self.root.after(500, self.show_active)

    def set_auto(self, on):
        """Auto-detect leads on or off. It runs in the background watcher; the button turns into its stop button."""
        self.auto_running = on
        if on: self.live_stamp = self.live_file_stamp()  # Ignore a customer left from an earlier run.
        self.buttons['auto'].configure(text=STOP_LABELS['auto'] if on else ACTIONS['auto'][0])
        self.messages['auto'].set('Running...' if on else ACTIONS['auto'][1])
        log_line(ACTIONS['auto'][0], 'on' if on else 'off')

    def toggle_auto(self):
        if self.auto_running and self.settings['auto_detect_always_on'].get():
            self.settings['auto_detect_always_on'].set(False)
            self.update_setting('auto_detect_always_on')  # Turns it off too.
        else:
            self.set_auto(not self.auto_running)

    def show_watcher_updates(self):
        """Show what the background watcher reports: Auto-detect under its button, Skip Canadian leads under its setting."""
        while True:
            try:
                kind, text = self.watcher_updates.get_nowait()
            except Empty:
                break
            if kind == 'auto':
                if text: log_line(ACTIONS['auto'][0], text)
                if self.auto_running and text:
                    self.messages['auto'].set(text if text.startswith(('Waiting for ', 'Cannot write ')) else 'Running...')
            else:
                if text: log_line('Skip Canadian leads', text)
                self.canada_status.set(f'{strftime("%H:%M:%S")}  {text}' if text else '')
        self.root.after(300, self.show_watcher_updates)

    def launch(self, action, *extra_args):
        if action == 'auto':
            self.toggle_auto()
            return
        if action in self.processes:
            self.stop(action)
            return
        terminal = not self.settings['hide_terminals'].get()
        # These work on the same call, so only one at a time, headset button included.
        if action in ('voicemail', 'forcedrop') and {'voicemail', 'forcedrop'} & self.processes.keys():
            self.messages[action].set('Wait for the other one to finish.')
            return
        try:
            updates = None
            if terminal:
                process = subprocess.Popen(self.runner_command('--run', action, *extra_args),
                                           creationflags=subprocess.CREATE_NEW_CONSOLE)
                self.messages[action].set(ACTIONS[action][1])
            else:
                stoppable = action in STOP_LABELS
                command = self.runner_command('--run-with-stop-pipe', action) if stoppable else action_command(action, *extra_args)
                process = subprocess.Popen(
                    command, creationflags=subprocess.CREATE_NO_WINDOW,
                    stdin=subprocess.PIPE if stoppable else subprocess.DEVNULL,
                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                    encoding='utf-8', errors='replace',
                )
                updates = Queue()
                self.messages[action].set('Running...')
                Thread(target=read_updates, args=(action, process, updates), daemon=True).start()
        except OSError as error:
            self.messages[action].set(f'Could not start action. {error}')
            return
        self.processes[action] = process, updates
        if process.stdin is not None:
            self.buttons[action].configure(text=STOP_LABELS[action])
        else:
            self.buttons[action].state(['disabled'])
        self.root.after(200, self.check_action, action)

    @staticmethod
    def runner_command(mode, action, *extra_args):
        return [str(PYTHON), '-B', '-X', 'utf8', '-u', str(MENU_SCRIPT), mode, action, *extra_args]

    def stop(self, action):
        process, _ = self.processes[action]
        if process.stdin is not None and not process.stdin.closed:
            process.stdin.close()
            self.buttons[action].state(['disabled'])
            self.messages[action].set('Stopping...')

    def check_action(self, action):
        process, updates = self.processes[action]
        if updates is None:
            code = process.poll()
        else:
            code = None
            while not updates.empty():
                update = updates.get_nowait()
                if isinstance(update, int):
                    code = update
                elif (process.stdin is None or not process.stdin.closed
                      or update.startswith(('Stopped', 'Saved '))):
                    self.messages[action].set(update)
            # The process has ended but its output never reported the end: finish anyway, so the
            # button does not stay on Cancel. Give its last lines a moment to arrive first.
            if code is None and process.poll() is not None:
                if not hasattr(process, 'rc_ended_at'):
                    process.rc_ended_at = monotonic()
                elif monotonic() - process.rc_ended_at > 1.5:
                    code = process.returncode
        if code is None:
            self.root.after(200, self.check_action, action)
            return
        if updates is not None:
            current = self.messages[action].get()
            if code:
                if current in ('Running...', 'Stopping...'):
                    self.messages[action].set(f'Action failed (exit code {code}).')
                elif action in STOP_LABELS and not current.startswith(('Stopped', 'Leads file not found')):
                    self.messages[action].set(f'Action failed (exit code {code}). {current}')
            elif current in ('Running...', 'Stopping...'):
                self.messages[action].set('Stopped.' if current == 'Stopping...' else 'Finished.')
        if process.stdin is not None:
            process.stdin.close()
        del self.processes[action]
        self.buttons[action].configure(text=ACTIONS[action][0])
        self.buttons[action].state(['!disabled'])

    def busy(self):
        """Why the menu cannot reload right now, or ''."""
        if any(button.instate(['disabled']) for button in self.act_buttons):
            return 'an ACT run is going'
        if self.text_message.get().startswith('Opening '):
            return 'a text is being opened'
        if self.text_message.get().startswith('Sending '):
            return 'a picture is being sent'
        if set(self.processes) - {'auto'}:
            return 'an action is running'
        if self.note_window is not None and self.note_window.winfo_exists():
            return 'the notes window is open'
        return ''

    def watch_escape(self, down=None, pause=0.015, kill=None, force_exit=lambda: os._exit(0)):
        """Background: Escape twice within half a second, whatever window is in front, ends everything: the running
        actions at once, then RC Menu. Holding the key counts as one press."""
        if down is None:
            import ctypes
            down = lambda: bool(ctypes.windll.user32.GetAsyncKeyState(0x1B) & 0x8000)
        held, last = down(), float('-inf')
        while True:
            now = down()
            if now and not held:
                at = monotonic()
                if at - last <= ESCAPE_SECONDS: break
                last = at
            held = now
            sleep(pause)
        self.escape_quit.set()
        log_line('RC Menu', 'Escape pressed twice: ending everything')
        (kill or self.kill_actions)()
        sleep(2)  # RC Menu closes itself (check_escape). If it is stuck, end it anyway.
        force_exit()

    def kill_actions(self):
        for process, _ in list(self.processes.values()):
            # Auto-detect and the loggers stop by themselves when RC Menu closes; ending them mid-write could cut a line.
            if process.stdin is not None or process.poll() is not None: continue
            subprocess.run(['taskkill.exe', '/PID', str(process.pid), '/T', '/F'], stdout=subprocess.DEVNULL,
                           stderr=subprocess.DEVNULL, creationflags=subprocess.CREATE_NO_WINDOW)

    def check_escape(self):
        if self.escape_quit.is_set():
            self.watcher_stop.set()
            self.kill_actions()
            self.root.destroy()
        else:
            self.root.after(50, self.check_escape)

    def refresh_all(self):
        """Check the status and reload the whole menu, with any changes to its program."""
        reason = self.busy()
        if reason:
            self.refresh(f' (menu not reloaded: {reason})')
            return
        self.refresh_button.state(['disabled'])
        self.debugger.set('Reloading...')
        result = Queue()

        def check():
            # Never close this menu for one that cannot open.
            try:
                test = subprocess.run([str(PYTHON), '-B', '-X', 'utf8', '-c', 'import rc_menu_ui'], cwd=SCRIPTS, timeout=20,
                                      creationflags=subprocess.CREATE_NO_WINDOW, stdin=subprocess.DEVNULL,
                                      stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                result.put(test.returncode == 0)
            except (OSError, subprocess.TimeoutExpired):
                result.put(False)

        Thread(target=check, daemon=True).start()
        self.finish_refresh(result)

    def finish_refresh(self, result):
        try:
            good = result.get_nowait()
        except Empty:
            self.root.after(50, self.finish_refresh, result)
            return
        reason = self.busy() or ('' if good else 'its program has an error')
        if not reason:
            try:
                self.keep()
            except OSError:
                reason = 'the fields could not be saved'
        if reason:
            self.refresh(f' (menu not reloaded: {reason})')
            return
        for process, _ in self.processes.values():
            if process.stdin is not None and not process.stdin.closed:
                process.stdin.close()
        self.restarting = True
        self.root.destroy()

    @staticmethod
    def live_customer():
        try:
            return json.loads(LIVE.read_text(encoding='utf-8'))
        except (OSError, ValueError):
            return None

    def keep(self):
        state = {'place': f'+{self.root.winfo_x()}+{self.root.winfo_y()}', 'tab': self.tabs.index('current'),
                 'live': self.live_customer(), 'customer': self.current_customer, 'name': self.customer_query.get(), 'details': self.customer_details.get(),
                 'query': self.asce_query.get(), 'sizes': {name: value.get() for name, value in self.sizes.items()},
                 'asce': self.asce_done, 'shown': {name: value.get() for name, value in self.asce_values.items()},
                 'prices': [[value.get() for value in pair] for pair in self.act_prices],
                 'act': self.act_message.get(), 'text': self.text_message.get(), 'picture': self.quote_picture,
                 'send': self.send_conversation}  # A pasted picture not sent yet: Send pics comes back.
        KEPT.parent.mkdir(parents=True, exist_ok=True)
        KEPT.write_text(json.dumps(state), encoding='utf-8')

    def restore(self):
        try:
            state = json.loads(KEPT.read_text(encoding='utf-8'))
            KEPT.unlink()
        except (OSError, ValueError):
            return
        try:
            self.live_seen = state['live']
            self.root.geometry(state['place'])
            self.tabs.select(state['tab'])
            self.current_customer = state['customer']
            self.customer_query.set(state['name'])
            self.customer_details.set(state['details'])
            self.asce_query.set(state['query'])
            for name, value in state['sizes'].items():
                self.sizes[name].set(value)
            self.show_prices(state['prices'])
            self.act_message.set(state['act'])
            self.text_message.set(state['text'])
            if state['picture'] and os.path.isfile(state['picture']):
                self.show_picture(state['picture'])
            if state.get('send'):
                self.show_send_pics(state['send'])
                log_line('Send pics', 'button shown again after Reload')
            if state['asce']:
                self.asce_done = tuple(state['asce'])
                for name, value in state['shown'].items():
                    self.asce_values[name].set(value)
            elif state['customer'] is not None and state['query']:
                self.auto_search_asce()  # It had not finished.
        except (KeyError, TypeError, ValueError, tk.TclError):
            pass  # From a different version of the menu.

    def refresh(self, note=''):
        self.debugger.set('Debugger: checking...')
        self.refresh_button.state(['disabled'])
        result = Queue()
        import rc_debug
        rc_debug.forget_port()  # Look again, so a restarted Edge or app is found.
        Thread(target=lambda: result.put(f'{status()} ({rc_debug.status_detail()})'), daemon=True).start()
        self.root.after(100, self.show_status, result, note)

    def show_status(self, result, note=''):
        try:
            value = result.get_nowait()
        except Empty:
            self.root.after(100, self.show_status, result, note)
            return
        self.debugger.set(f'Debugger: {value}{note}')
        self.refresh_button.state(['!disabled'])
