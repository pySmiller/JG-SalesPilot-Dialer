"""The Building tab: customer search, ASCE wind and snow, the ACT entry (act.exe), prices, the quote picture and
the text to the customer."""
import base64
import json
import math
import os
import re
import subprocess
import tkinter as tk
from decimal import ROUND_HALF_UP, Decimal
from queue import Empty, Queue
from time import monotonic
from threading import Thread, Timer
from tkinter import ttk

from rc_act_window import get_act_window, show_act_window
from rc_add_lead import digits
from rc_auto_add import LIVE
from ui.actions import log_line
from ui.config import ACT_SIZE, ASCE_LOOKUP, DEPOSIT, MIN_WIND, PRICES, PYTHON, QUOTE_THUMB, SCRIPTS
from ui.leads import abbreviate_state, act_customer, lead_name, lead_summary, lead_zip, search_leads


def read_asce(process, updates):
    """Queue (field, text) for each line of the ASCE lookup, then its exit code."""
    first = True
    with process.stdout:
        for output in process.stdout:
            line = output.strip()
            if line.startswith('Wind: '):
                updates.put(('wind', line.removeprefix('Wind: ')))
            elif line.startswith('Snow: '):
                updates.put(('snow', line.removeprefix('Snow: ')))
            elif line.startswith(('ASCE ', 'Playwright is missing')):
                updates.put(('error', line))
            elif ': error: ' in line:
                updates.put(('error', line.split(': error: ', 1)[1]))
            elif first and line and not line.startswith(('usage:', 'Traceback')):
                updates.put(('location', abbreviate_state(line)))  # The lookup prints the matched location first.
            first = False
    updates.put(process.wait())


NA_SNOW = 40  # Snow load used when ASCE gives "NA".


def act_loads(wind, snow):
    """ASCE's wind and snow text as whole numbers for ACT, rounded up. None if either is not a plain value."""
    wind = re.fullmatch(r'([0-9]+(?:\.[0-9]+)?)\s*V?mph', wind.strip(), re.IGNORECASE)
    if re.fullmatch(r'n/?a', snow.strip(), re.IGNORECASE):
        snow = NA_SNOW  # ASCE has no snow number here (Alaska).
    else:
        snow = re.fullmatch(r'([0-9]+(?:\.[0-9]+)?)\s*lb/ft(?:²|2)', snow.strip(), re.IGNORECASE)
        if snow is None:
            return None
        snow = math.ceil(float(snow[1]))
    if wind is None:
        return None
    return {'Wind': max(MIN_WIND, math.ceil(float(wind[1]))), 'Snow': snow}


def price_lines(price):
    """ACT's price text, such as $24,425.78, as a (price, deposit) pair for each entry in PRICES."""
    amount = Decimal(price.strip().removeprefix('$').replace(',', ''))
    cent = Decimal('0.01')
    prices = [(amount * factor).quantize(cent, ROUND_HALF_UP) for _, factor in PRICES]
    return [(f'${value:,}', f'${(value * DEPOSIT).quantize(cent, ROUND_HALF_UP):,}') for value in prices]


def parse_inches(text):
    """Read 40, 40.5, 40' or 40' 6" as whole inches. Plain numbers are feet."""
    match = re.fullmatch(r"""(\d{1,4}(?:\.\d+)?)\s*'?(?:(?<=')\s*-?\s*(\d{1,2})\s*"?)?""", text.strip(), re.ASCII)
    if match is None:
        return None
    inches = float(match[1]) * 12 + int(match[2] or 0)
    if int(match[2] or 0) > 11 or inches < 1 or abs(inches - round(inches)) > 0.001:
        return None
    return round(inches)


def run_act_size(window, sizes, loads, result):
    """Enter the sizes while wind and snow are still being looked up. loads is a Queue that gets a line for the helper."""
    command = [str(ACT_SIZE), 'size', '-Window', str(window), '-Sticker', str(dict(PRICES)['Sticker shock'])]  # The quote shows this price.
    for name, number in sizes.items():  # Customer goes along as base64.
        command += [f'-{name}', str(number)]
    try:
        process = subprocess.Popen(command, creationflags=subprocess.CREATE_NO_WINDOW, stdin=subprocess.PIPE,
                                   stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True, errors='replace')
    except OSError as error:
        result.put(('done', f'Could not start the ACT entry. {error}'))
        return
    line = None
    deadline = monotonic() + 240
    while line is None and process.poll() is None and monotonic() < deadline:
        try:
            line = loads.get(timeout=0.1)
        except Empty:
            pass
    stop = Timer(900, process.kill)
    stop.start()
    try:
        with process.stdin:
            if line:
                process.stdin.write(line + '\n')
    except OSError:
        pass  # The helper already stopped; its last line says why.
    last = ''
    with process.stdout:
        for output in process.stdout:
            text = output.strip()
            if text.startswith('PRICE '):
                result.put(('price', text.removeprefix('PRICE ')))
            elif text == 'CLEAR':
                result.put(('clear', None))
            elif text.startswith('PICTURE '):
                result.put(('picture', base64.b64decode(text.removeprefix('PICTURE ')).decode()))
            elif text == 'FILES' or text.startswith('FILES '):
                result.put(('files', base64.b64decode(text.removeprefix('FILES')).decode()))  # The PNG on the clipboard, if any.
            elif text in ('QUOTE', 'CALCULATE', 'OPTIMIZE'):
                result.put((text.lower(), None))
            if text:
                last = text
    code = process.wait()
    finished = stop.is_alive()
    stop.cancel()
    if not finished:
        result.put(('done', 'ACT took too long. Check the values in ACT.'))
    elif code == 0 and last.split(' ', 1)[0] == 'OK':
        result.put(('done', f"Entered and calculated. {last.removeprefix('OK').strip()}".strip()))
    else:
        result.put(('done', last if last.startswith('Stopped:') else f'ACT entry failed (exit code {code}).'))


def run_open_text(phone, png, result):
    """Open a RingCentral text to the customer and paste the quote picture. Nothing is sent."""
    try:
        done = subprocess.run([str(PYTHON), '-B', '-X', 'utf8', '-u', str(SCRIPTS / 'rc_open_text.py'), '--live'],
                              input=f'{phone}\n{png}\n', creationflags=subprocess.CREATE_NO_WINDOW, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, encoding='utf-8', errors='replace', timeout=60)
        lines = done.stdout.strip().splitlines()
        last = lines[-1] if lines else ''
        # The conversation the picture went into, for Send pics.
        conversation = next((line.removeprefix('Conversation: ') for line in lines if line.startswith('Conversation: ')), None)
        if done.returncode == 0 and last.startswith('Done.'):
            result.put((last.removeprefix('Done.').strip(), conversation if 'picture pasted' in last else None))
        elif last.startswith('Stopped:'):
            result.put(('RingCentral text: ' + last, None))
        else:
            result.put((f'Text not opened (exit code {done.returncode}).', None))
    except (OSError, subprocess.TimeoutExpired) as error:
        result.put((f'Text not opened ({type(error).__name__}).', None))


def run_start_quote(customer, result):
    """Run scripts\\vault\\start_quote.py for the customer; put its last line (Done. or why it stopped) in result."""
    try:
        done = subprocess.run([str(PYTHON), '-B', '-X', 'utf8', '-u', str(SCRIPTS / 'vault' / 'start_quote.py')],
                              input=json.dumps(customer) + '\n', creationflags=subprocess.CREATE_NO_WINDOW,
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT, encoding='utf-8', errors='replace',
                              timeout=240)
        lines = [line.strip() for line in done.stdout.splitlines() if line.strip()]
        for line in lines:
            log_line('Vault', line)
        result.put(lines[-1] if lines else f'Vault stopped (exit code {done.returncode}).')
    except subprocess.TimeoutExpired:
        result.put('Vault took too long and was stopped.')
    except OSError as error:
        result.put(f'Could not start Vault. {error}')


def run_send_picture(conversation, result):
    """Send the picture pasted in that conversation. Puts (message, sent): sent is False only when nothing was sent."""
    try:
        done = subprocess.run([str(PYTHON), '-B', '-X', 'utf8', '-u', str(SCRIPTS / 'rc_open_text.py'), '--live', '--send-picture'],
                              input=f'{conversation}\n', creationflags=subprocess.CREATE_NO_WINDOW, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, encoding='utf-8', errors='replace', timeout=60)
        lines = done.stdout.strip().splitlines()
        last = lines[-1] if lines else ''
        if done.returncode == 0 and last.startswith('Done.'):
            result.put(('Picture sent.', True))
        elif last.startswith('Stopped:'):
            result.put(('RingCentral text: ' + last, 'NOT sent' not in last))
        else:
            result.put((f'Send pics failed (exit code {done.returncode}). Check whether the picture was sent.', True))
    except subprocess.TimeoutExpired:
        result.put(('Send pics took too long. Check whether the picture was sent.', True))
    except OSError as error:
        result.put((f'Send pics could not start ({type(error).__name__}). Nothing was sent.', False))


class BuildingTab:
    """The Building tab's part of the menu. Menu inherits it, so these work on the same window and fields."""

    def add_building_tab(self, tabs):
        tab = ttk.Frame(tabs, padding=12)
        tab.columnconfigure(0, weight=1)
        tabs.add(tab, text='Building')
        self.building_tab = tab
        search = ttk.Frame(tab)
        search.grid(sticky='ew')
        search.columnconfigure(1, weight=1)
        self.add_customer_search(search)
        ttk.Label(search, text='ZIP or address').grid(row=2, column=0, sticky='w', padx=(0, 8))
        self.asce_query = tk.StringVar(self.root)
        entry = ttk.Entry(search, textvariable=self.asce_query)
        entry.grid(row=2, column=1, sticky='ew', padx=(0, 6))
        entry.bind('<Return>', lambda event: self.search_asce())
        self.asce_button = ttk.Button(search, text='Search', command=self.search_asce)
        self.asce_button.grid(row=2, column=2)

        results = ttk.Frame(tab)
        results.grid(sticky='ew', pady=(8, 0))
        results.columnconfigure(0, weight=2, uniform='asce')
        results.columnconfigure((1, 2), weight=1, uniform='asce')
        self.asce_values = {}
        for column, (key, label) in enumerate((('location', 'Location'), ('wind', 'Wind'), ('snow', 'Snow'))):
            ttk.Label(results, text=label, foreground='#64748b').grid(row=0, column=column, sticky='w')
            self.asce_values[key] = tk.StringVar(self.root, value='—')
            ttk.Label(results, textvariable=self.asce_values[key], font=('Segoe UI', 10, 'bold'),
                      wraplength=210 if key == 'location' else 105).grid(row=1, column=column, sticky='nw')
        self.asce_message = tk.StringVar(self.root)
        self.asce_running, self.asce_waiting = None, []  # The search under way and who to tell when it ends.
        self.asce_done = None  # The last finished search and its wind and snow.
        self.asce_next = None  # A filled-in ZIP waiting for the search under way to end.
        ttk.Label(tab, textvariable=self.asce_message, foreground='#64748b', wraplength=450).grid(
            sticky='w', pady=(4, 0))

        sizes = ttk.Frame(tab)
        sizes.grid(sticky='ew', pady=(4, 0))
        sizes.columnconfigure((0, 1, 2), weight=1, uniform='size')
        self.sizes = {}
        for column, name in enumerate(('Width', 'Length', 'Height')):
            pad = (0 if column == 0 else 3, 0 if column == 2 else 3)
            ttk.Label(sizes, text=name, foreground='#64748b').grid(row=0, column=column, sticky='w', padx=pad)
            self.sizes[name] = tk.StringVar(self.root)
            ttk.Entry(sizes, textvariable=self.sizes[name], width=10).grid(row=1, column=column, sticky='ew', padx=pad)

        act_row = ttk.Frame(tab)
        act_row.grid(sticky='ew', pady=(8, 0))
        act_row.columnconfigure((0, 1, 2), weight=1, uniform='act')
        self.act_message = tk.StringVar(self.root)
        self.act_buttons = []
        self.act_prices = []  # Prices from the latest run, for whichever model it was.
        for column, kind in enumerate(('M Model', 'CC')):
            button = ttk.Button(act_row, text=kind, style='Menu.TButton', command=lambda name=kind: self.open_act(name))
            button.grid(row=0, column=column, sticky='ew', padx=(0, 3) if column == 0 else (3, 3))
            button.bind('<Return>', lambda event: event.widget.invoke())
            button.bind('<KP_Enter>', lambda event: event.widget.invoke())
            self.act_buttons.append(button)
        # Future: starts a Future Buildings quote in Vault for the same customer (scripts\vault\start_quote.py).
        self.future_button = ttk.Button(act_row, text='Future', style='Menu.TButton', command=self.open_vault)
        self.future_button.grid(row=0, column=2, sticky='ew', padx=(3, 0))
        self.future_button.bind('<Return>', lambda event: event.widget.invoke())
        self.future_button.bind('<KP_Enter>', lambda event: event.widget.invoke())
        prices = ttk.Frame(tab)
        prices.grid(sticky='ew', pady=(6, 0))
        prices.columnconfigure((0, 1, 2), weight=1, uniform='price')
        for column, label in ((1, 'Price'), (2, f'{DEPOSIT:.0%} deposit')):
            ttk.Label(prices, text=label, foreground='#64748b').grid(row=0, column=column, sticky='e')
        for row, (label, _) in enumerate(PRICES, 1):
            ttk.Label(prices, text=label, foreground='#64748b').grid(row=row, column=0, sticky='w')
            values = tk.StringVar(self.root, value='—'), tk.StringVar(self.root, value='—')
            self.act_prices.append(values)
            for column, value in enumerate(values, 1):
                ttk.Label(prices, textvariable=value, font=('Segoe UI', 10, 'bold')).grid(row=row, column=column, sticky='e')
        ttk.Label(tab, textvariable=self.act_message, foreground='#64748b', wraplength=450).grid(
            sticky='w', pady=(3, 0))
        self.text_message = tk.StringVar(self.root)
        ttk.Label(tab, textvariable=self.text_message, foreground='#64748b', wraplength=450).grid(sticky='w')
        # Shown once the quote picture is pasted in the customer's text; sends just that picture, then grays out.
        self.send_conversation = None
        self.send_button = ttk.Button(tab, text='Send pics', style='Menu.TButton', command=self.send_pics)
        self.send_button.grid(sticky='ew', pady=(6, 0))
        self.quote_label = ttk.Label(tab, cursor='hand2')
        self.quote_label.grid(sticky='w', pady=(6, 0))
        self.send_button.grid_remove()  # Hide after the preview has been assigned its own row.
        self.quote_label.bind('<Button-1>', self.open_picture)
        self.show_picture(None)

    def open_act(self, kind):
        texts = {name: value.get().strip() for name, value in self.sizes.items()}
        sizes = {}
        if any(texts.values()):
            for name, text in texts.items():
                sizes[name] = parse_inches(text)
                if sizes[name] is None:
                    self.act_message.set(f'Enter {name.lower()} in feet, such as 40 or 40\' 6", or clear all three.')
                    return
        window, error = (get_act_window if sizes else show_act_window)(kind)  # Entries run in the background.
        self.act_message.set(error)
        if window is None or not sizes:
            return
        query = self.asce_query.get().strip()
        row = self.current_customer
        if row is not None and self.customer_query.get().strip() != lead_name(row):
            row = None  # The name was edited after picking, so it may be someone else.
        details = json.dumps(act_customer(row, query)).encode()
        sizes['Customer'] = base64.b64encode(details).decode()
        sizes['Model'] = kind.replace(' ', '-')  # M-Model or CC, for the quote's file names.
        loads = Queue()
        if self.asce_done is not None and self.asce_done[0] == query:
            line = self.loads_line(True)
            if line.startswith('FAIL'):
                self.act_message.set(f'{kind}: Nothing was entered. {line.removeprefix("FAIL ")}')
                return
            _, wind, snow = line.split()
            sizes.update(Wind=wind, Snow=snow)
            loads.put('')  # Nothing left to send.
        elif self.asce_running == query:
            self.asce_waiting.append(lambda found: loads.put(self.loads_line(found)))
        elif self.asce_running is not None:
            # Another customer's search is running. Enter the rest now; this one's search follows it.
            self.asce_waiting.append(lambda _: self.search_for_act(query, loads))
        elif not self.search_asce(lambda found: loads.put(self.loads_line(found))):
            self.act_message.set('Wind and snow are needed too. Check the ZIP or address.')
            return
        self.show_prices([('—', '—')] * len(PRICES))
        for button in self.act_buttons:
            button.state(['disabled'])
        self.show_picture(None)
        self.text_message.set('')
        self.hide_send_pics()
        self.act_message.set(f'Entering customer, sizes, wind and snow in {kind}, then calculating...')
        result = Queue()
        Thread(target=run_act_size, args=(window, sizes, loads, result), daemon=True).start()
        # Kept now, since another customer may be showing by the time ACT is done.
        self.check_act(kind, result, digits(row['phone']) if row is not None else '')

    def open_vault(self):
        """Future: the customer picked here (the same one M Model and CC use), typed into Vault's Create Quote."""
        query = self.asce_query.get().strip()
        row = self.current_customer
        if row is not None and self.customer_query.get().strip() != lead_name(row):
            row = None  # The name was edited after picking, so it may be someone else.
        if row is None or not digits(row['phone']):
            self.act_message.set('Future: pick a customer with a phone number first.')
            return
        customer = act_customer(row, query)
        customer['phone'] = row['phone'].strip()
        self.future_button.state(['disabled'])
        self.act_message.set(f'Future: starting a Vault quote for {lead_name(row)}...')
        result = Queue()
        Thread(target=run_start_quote, args=(customer, result), daemon=True).start()
        self.check_vault(result)

    def check_vault(self, result):
        try:
            message = result.get_nowait()
        except Empty:
            self.root.after(200, self.check_vault, result)
            return
        self.act_message.set(f'Future: {message}')
        self.future_button.state(['!disabled'])

    def search_for_act(self, query, loads):
        """Get wind and snow for an ACT entry already under way, whatever the search field says by now."""
        def then(found):
            loads.put(self.loads_line(found))
        if self.asce_done is not None and self.asce_done[0] == query:
            then(True)
        elif self.asce_running == query:
            self.asce_waiting.append(then)
        elif self.asce_running is not None:
            self.asce_waiting.append(lambda _: self.search_for_act(query, loads))
        elif not self.search_asce(then, query):
            loads.put('FAIL The wind and snow search could not start. Check the ZIP or address.')

    def loads_line(self, found):
        """The line the ACT helper reads: the wind and snow to enter, or why there are none."""
        if not found:
            return 'FAIL The wind and snow search failed.'
        _, wind, snow = self.asce_done
        loads = act_loads(wind, snow)
        if loads is None:
            return f'FAIL ASCE gave wind "{wind}" and snow "{snow}".'
        return f'LOADS {loads["Wind"]} {loads["Snow"]}'

    def show_picture(self, path):
        """Show the small strip of building views. Clicking it opens the full picture. None hides it."""
        self.quote_picture = path
        self.quote_image = None
        if path is not None:
            try:
                self.quote_image = tk.PhotoImage(master=self.root, file=QUOTE_THUMB)
            except tk.TclError:
                pass
        if self.quote_image is None:
            self.quote_label.grid_remove()
        else:
            self.quote_label.configure(image=self.quote_image)
            self.quote_label.grid()

    def open_picture(self, event):
        try:
            os.startfile(self.quote_picture)
        except OSError:
            self.act_message.set(f'The picture could not be opened: {self.quote_picture}')

    def show_prices(self, texts):
        for values, pair in zip(self.act_prices, texts):
            for value, text in zip(values, pair):
                value.set(text)

    def check_act(self, kind, result, phone):
        while True:
            try:
                event, value = result.get_nowait()
            except Empty:
                self.root.after(100, self.check_act, kind, result, phone)
                return
            if event == 'price':
                self.show_prices(price_lines(value))
                self.act_message.set(f'{kind}: Price updated.')
            elif event == 'picture':
                self.show_picture(value)
            elif event == 'quote':
                self.act_message.set(f'{kind}: Priced. Creating the quote picture...')
            elif event == 'files':
                self.open_customer_text(phone, value)
            elif event == 'calculate':
                self.act_message.set(f'{kind}: Calculating...')
            elif event == 'optimize':
                self.act_message.set(f'{kind}: Optimizing (cheapest option)...')
            elif event == 'clear':
                self.show_prices([('—', '—')] * len(PRICES))
                self.act_message.set(f'{kind}: Applying the cheapest option...')
            else:
                break
        self.act_message.set(f'{kind}: {value}')
        for button in self.act_buttons:
            button.state(['!disabled'])

    def open_customer_text(self, phone, png):
        """When the quote files are saved."""
        if not phone:
            self.text_message.set('No text opened, since no customer with a phone number was chosen.')
            return
        self.text_message.set('Opening a text in RingCentral...')
        self.hide_send_pics()
        result = Queue()
        Thread(target=run_open_text, args=(phone, png, result), daemon=True).start()
        self.check_text(result)

    def check_text(self, result):
        try:
            text, conversation = result.get_nowait()
        except Empty:
            self.root.after(100, self.check_text, result)
            return
        self.text_message.set(text)
        log_line('Send pics', 'picture pasted: button shown' if conversation else 'no picture pasted: button stays hidden')
        if conversation:  # The picture is in the Text box: Send pics can send it.
            self.show_send_pics(conversation)

    def show_send_pics(self, conversation):
        self.send_conversation = conversation
        self.send_button.state(['!disabled'])
        self.send_button.grid()

    def hide_send_pics(self):
        if self.send_conversation: log_line('Send pics', 'button hidden')
        self.send_conversation = None
        self.send_button.grid_remove()

    def send_pics(self):
        """Send the pasted picture, once. The button stays grayed out unless nothing was sent."""
        if not self.send_conversation or self.send_button.instate(['disabled']):
            return
        self.send_button.state(['disabled'])
        log_line('Send pics', 'clicked')
        self.text_message.set('Sending the picture...')
        result = Queue()
        Thread(target=run_send_picture, args=(self.send_conversation, result), daemon=True).start()
        self.check_send(result)

    def check_send(self, result):
        try:
            text, sent = result.get_nowait()
        except Empty:
            self.root.after(100, self.check_send, result)
            return
        self.text_message.set(text)
        log_line('Send pics', text)
        if not sent:
            self.send_button.state(['!disabled'])  # Nothing went out, so it can be tried again.
        else:
            self.send_conversation = None  # Sent (or maybe sent): never again, Reload included.

    def add_customer_search(self, parent):
        ttk.Label(parent, text='Customer').grid(row=0, column=0, sticky='w', padx=(0, 8))
        self.customer_query = tk.StringVar(self.root)
        self.customer_details = tk.StringVar(self.root)
        self.customer_matches = []
        self.current_customer = None
        self.customer_entry = entry = ttk.Entry(parent, textvariable=self.customer_query)
        entry.grid(row=0, column=1, columnspan=2, sticky='ew')
        ttk.Label(parent, textvariable=self.customer_details, foreground='#64748b', wraplength=370).grid(
            row=1, column=1, columnspan=2, sticky='w', pady=(2, 6))
        self.customer_list = tk.Listbox(self.root, font=('Segoe UI', 9), activestyle='none', exportselection=False,
                                        relief='solid', borderwidth=1, highlightthickness=0, takefocus=False)
        entry.bind('<KeyRelease>', self.customer_typed)
        entry.bind('<Down>', lambda event: self.move_customer(1))
        entry.bind('<Up>', lambda event: self.move_customer(-1))
        entry.bind('<Return>', lambda event: self.pick_customer())
        entry.bind('<Escape>', lambda event: self.hide_customers())
        for widget in (entry, self.customer_list):
            widget.bind('<FocusOut>', lambda event: self.root.after(50, self.customer_focus_left))
        self.customer_list.bind('<ButtonRelease-1>', self.click_customer)

    TYPING_WIDGETS = (tk.Entry, ttk.Entry, tk.Text, tk.Listbox, tk.Spinbox, ttk.Spinbox, ttk.Combobox)

    def click_away(self, event):
        widget = event.widget
        if not hasattr(widget, 'winfo_toplevel') or isinstance(widget, self.TYPING_WIDGETS):
            return  # Clicked into a field: it takes the cursor as usual.
        try:
            focused = self.root.focus_get()
        except (KeyError, tk.TclError):
            return
        if isinstance(focused, self.TYPING_WIDGETS) and widget.winfo_toplevel() is focused.winfo_toplevel():
            widget.winfo_toplevel().focus_set()  # The window keeps the keyboard; no field shows a cursor.

    def customer_focus_left(self):
        # Clicking the list moves the focus there, so keep it open until the click is released.
        if self.root.focus_get() not in (self.customer_entry, self.customer_list):
            self.hide_customers()

    def customer_typed(self, event):
        if event.keysym in ('Up', 'Down', 'Return', 'Escape', 'Tab', 'Shift_L', 'Shift_R', 'Control_L', 'Control_R',
                            'Alt_L', 'Alt_R', 'Left', 'Right', 'Home', 'End'):
            return
        self.customer_details.set('')
        query = self.customer_query.get()
        self.customer_matches = search_leads(self.lead_records, query)
        self.customer_list.delete(0, 'end')
        if not self.customer_matches:
            self.hide_customers()
            if query.strip():
                self.customer_details.set('No matching customers.')
            return
        for row in self.customer_matches:
            self.customer_list.insert('end', lead_summary(row))
        self.customer_list.selection_set(0)
        entry = self.customer_entry
        self.customer_list.configure(height=len(self.customer_matches))
        self.customer_list.place(x=entry.winfo_rootx() - self.root.winfo_rootx(),
                                 y=entry.winfo_rooty() - self.root.winfo_rooty() + entry.winfo_height(),
                                 width=entry.winfo_width())
        self.customer_list.lift()

    def hide_customers(self):
        self.customer_list.place_forget()
        self.customer_matches = []

    def move_customer(self, step):
        if self.customer_matches:
            selected = self.customer_list.curselection()
            index = ((selected[0] if selected else -1) + step) % len(self.customer_matches)
            self.customer_list.selection_clear(0, 'end')
            self.customer_list.selection_set(index)
            self.customer_list.see(index)
        return 'break'

    def click_customer(self, event):
        index = self.customer_list.nearest(event.y)
        if 0 <= index < len(self.customer_matches):
            self.pick_customer(index)

    def pick_customer(self, index=None):
        if not self.customer_matches:
            return
        if index is None:
            selected = self.customer_list.curselection()
            index = selected[0] if selected else 0
        self.show_customer(self.customer_matches[index])

    def show_customer(self, row):
        self.hide_customers()
        self.current_customer = row
        self.customer_query.set(lead_name(row))
        self.customer_entry.icursor('end')
        self.customer_details.set(lead_summary(row))
        # Never leave the previous customer's ZIP in place.
        self.asce_query.set(lead_zip(row))
        self.auto_search_asce()

    def auto_search_asce(self):
        """Search for the ZIP that was just filled in, or after the search under way ends."""
        query = self.asce_query.get().strip()
        self.asce_next = None
        if self.asce_running is not None:
            if query != self.asce_running:
                self.asce_next = query
        elif not query:
            self.asce_done = None  # Never leave the previous customer's wind and snow in place.
            for value in self.asce_values.values():
                value.set('—')
            self.asce_message.set('')
        elif self.asce_done is None or self.asce_done[0] != query:
            self.search_asce()

    @staticmethod
    def live_file_stamp():
        try:
            return LIVE.stat().st_mtime_ns
        except OSError:
            return None

    def refresh_live_customer(self):
        """While auto-detect runs, show the customer open in RingCentral each time it changes."""
        if not self.auto_running:
            return
        stamp = self.live_file_stamp()
        if stamp is None or stamp == self.live_stamp:
            return
        try:
            customer = json.loads(LIVE.read_text(encoding='utf-8'))
        except (OSError, ValueError):
            return  # Try again on the next refresh.
        self.live_stamp = stamp
        seen, self.live_seen = self.live_seen, None
        if customer == seen:
            return  # Reported again after a Reload. Keep whoever is on the Building tab.
        self.show_live_customer(customer)

    def show_live_customer(self, customer):
        if not customer['zip'].strip():
            # The agent page has no ZIP, so use one saved for the same person.
            phone, first = digits(customer['phone']), customer['first'].strip().lower()
            customer['zip'] = next((lead_zip(row) for row in self.lead_records if phone and row['zip'].strip()
                                    and digits(row['phone']) == phone and row['first'].strip().lower() == first), '')
        self.show_customer(customer)

    def search_asce(self, then=None, query=None):
        """Start a search and return True, or return False. When it ends, then() gets whether it worked."""
        if self.asce_button.instate(['disabled']):
            return False
        if query is None:
            query = self.asce_query.get().strip()
        if not query or (query.isdigit() and not (query.isascii() and len(query) == 5)):
            self.asce_message.set('Enter a five-digit ZIP code or a full U.S. address.')
            return False
        self.asce_done = None
        for value in self.asce_values.values():
            value.set('—')
        try:
            process = subprocess.Popen(
                [str(PYTHON), '-B', '-X', 'utf8', '-u', str(ASCE_LOOKUP), '--headless', '--', query],
                creationflags=subprocess.CREATE_NO_WINDOW, stdin=subprocess.DEVNULL,
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, encoding='utf-8', errors='replace',
            )
        except OSError as error:
            self.asce_message.set(f'Could not start the search. {error}')
            return False
        self.asce_running, self.asce_waiting = query, [then] if then is not None else []
        self.asce_button.state(['disabled'])
        self.asce_message.set(f'Searching ASCE for {query}...')
        updates = Queue()
        Thread(target=read_asce, args=(process, updates), daemon=True).start()
        self.check_asce(query, updates, None)
        return True

    def check_asce(self, query, updates, error):
        while not updates.empty():
            update = updates.get_nowait()
            if isinstance(update, int):
                if update:
                    self.asce_message.set(error or f'ASCE search failed (exit code {update}).')
                else:
                    self.asce_message.set('')
                    self.asce_done = query, self.asce_values['wind'].get(), self.asce_values['snow'].get()
                self.asce_button.state(['!disabled'])
                waiting, self.asce_running, self.asce_waiting = self.asce_waiting, None, []
                for then in waiting:
                    then(update == 0)
                # A customer filled in meanwhile, unless the field was edited since.
                following, self.asce_next = self.asce_next, None
                if following is not None and following == self.asce_query.get().strip():
                    self.auto_search_asce()
                return
            key, text = update
            if key == 'error':
                error = text
            else:
                self.asce_values[key].set(text)
        self.root.after(100, self.check_asce, query, updates, error)
