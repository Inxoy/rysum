"""The printable guide to the Novation Launch Control XL 3 (docs/launch-control/).

    python scripts/make_launch_guide.py            mapping.json -> Rysum-Launch-Control-XL3.pdf (needs XeLaTeX)

mapping.json is written by the program itself, so the guide says what the controls really do. After a change of the
built-in preset: RYSUM_ONLY_MIDI=1 RYSUM_LAUNCH_DUMP=<...>/docs/launch-control/mapping.json RysumUiSnapshot <samples> <out>
"""
import json, pathlib, re, shutil, subprocess, sys, tempfile

ROOT = pathlib.Path(__file__).resolve().parent.parent
OUT = ROOT / "docs" / "launch-control"
STOPS = ["Praestant 16′", "Praestant 8′", "Gedackt 8′", "Octave 4′", "Octave 2′", "Sesquialtera", "Mixtur", "Trompete 8′"]

# page: what it is for, what each row does (encoders 1-3, faders, buttons 1-2), something to try
W, B = "Wind of each stop", "Pull a stop: on / off"
TEXT = {
    1: ("The page to start on: the stops, their wind and volume, and the main switches.",
        ["Volume of each stop", "How much of the stop dissolves into its grain cloud", "Speed of its motion through the room; the middle stands still", W, B, "The main switches: on / off"],
        "Pull two stops, raise their faders, then turn row 3 slowly away from the middle: the pipes begin to travel."),
    2: ("How the air gets into the pipes, and where it escapes.",
        ["Breath: the noise of the wind at the pipe's mouth", "Wind leak of the stop", "Tremulant of this stop alone", W, B, "HOLD: this stop gets full wind; let go and it falls back"],
        "Play a held chord with the faders low and tap the lower buttons in rhythm: accents without touching the keys."),
    3: ("Each stop as a cloud of small grains of its own sound.",
        ["Amount: pipe (left) to cloud (right)", "Width of the cloud in the room", "Grain size", W, B, "Cloud on / off"],
        "Switch one stop's cloud on, open its width, then make the grains small: a pipe turns to dust around you."),
    4: ("The fine controls of the same clouds.",
        ["Density: grains per second", "Scatter in time", "Random pitch", W, B, "Lay the grains level with your ears"],
        "Go back and forth between pages 3 and 4 with Page up / down while a chord sounds."),
    5: ("How a pipe speaks: its beginning, its overtones, its repeats.",
        ["Speech: the attack of the pipe", "Level of the overtones", "The pipe speaks again and again", W, B, "Only the attack: on / off"],
        "Only the attack plus repeated speech makes an organ stop into percussion."),
    6: ("How the stops move through the room.",
        ["Figure of the motion", "Speed; the middle stands still", "Depth: how far it goes", W, B, "HOLD: the stop stands still where it is"],
        "Give each stop another figure, then freeze single ones by holding the lower buttons."),
    7: ("Where each stop is.",
        ["Distance", "Height", "Size of the source: a point or a wide body", W, B, "HOLD: the stop is close to you"],
        "Put everything far away, then fetch one stop at a time to your ear."),
    8: ("Everything of ONE stop. Choose it with the first row of buttons or Track left / right; the screen shows its name.",
        ["The rest of its grain cloud", "The pipe itself", "Motion and wind", "Its main controls", "CHOOSE the stop this page works on", "Its switches (three of them only while held)"],
        "The page for sound design: choose a stop, shape it with 32 controls, choose the next."),
    9: ("Eight macros: one fader takes many things along. Nothing jumps; everything reaches its end together.",
        ["Wind of each stop", "Volume of each stop", "The whole instrument", "THE MACROS", B, "HOLD: the macro above is thrown to its end"],
        "A build-up for the stage: raise the first macro over a minute, then throw another on the last chord."),
    10: ("The room and the sound of the whole organ.",
         ["Reverb and simulated room", "The whole organ", "Decay and special effects", W, B, "The effect of row 3 above it: on / off"],
         "Set the amounts in row 3 once, then play the effects with the buttons under them."),
    11: ("Things that break: the pipes, the room, the picture.",
         ["Glitches of the pipes", "Glitches of the room", "Glitches of the picture", W, B, "HOLD: the picture's glitch above at full"],
         "With the 3D Saal on a second monitor the lower buttons are a drum kit for the eyes."),
    12: ("The 3D Saal: light, weather and what the pipes do.",
         ["Light and weather", "Surfaces, trails, the pipes' light", "Choreography and walls", W, B, "Actions in the Saal"],
         "Turn the time of day slowly through a long chord, then send a pressure wave into the last one. (Rysum's window has to be open; the magnet needs the 3D view.)"),
}
P13 = [
    ["Clock position", "Zoom", "A (start)", "B (end)", "Tempo", "Grid", "", ""],
    ["Which point", "Time", "Value", "Bend", "Shape", "Rate", "Depth", ""],
    ["Length", "Stretch", "Offset", "Loop on / off", "", "", "", ""],
    [f"Lane {i}" for i in range(1, 9)],
    [f"Lane {i}" for i in range(1, 9)],
    ["Point back", "Point on", "Set a point", "Delete the point", "Marker back", "Marker on", "A–B on / off", "Undo"]]
MACROS = [("Storm", "Sturm", "tremulant (on from the middle) with its depth and speed, wind leaks, bellows, breath of every stop"),
          ("Fog", "Nebel", "reverb, scattering, air, fog in the 3D view, size of every source"),
          ("Atomise", "Zerstäuben", "every stop into its grain cloud: amount, width, scatter up, grain size down"),
          ("Far away", "Ferne", "distance of every stop, distance and depth emphasis of the whole"),
          ("Whirl", "Wirbel", "depth and speed of every motion, Doppler; stops that stand still start to turn from the middle on"),
          ("Decay", "Verfall", "decay, dropouts, erosion of the room, walls and wear in the 3D view"),
          ("Glass", "Glas", "ice, detune, overtones of every stop, shine"),
          ("Dream", "Traum", "double exposure, exposure, echoes, smearing, light trails")]


def tex(s):
    s = str(s)
    for a, b in (("\\", r"\textbackslash "), ("&", r"\&"), ("%", r"\%"), ("#", r"\#"), ("_", r"\_"), ("$", r"\$")):
        s = s.replace(a, b)
    return s


def short(name, stops):
    """'Gedackt 8' Wind' -> 'Wind' where the column says the stop already"""
    for s in stops:
        for form in (s, s.replace("′", "'")):
            if name.startswith(form + " "):
                return name[len(form) + 1:]
    return name


def nice(n):
    """the program's name of a parameter without the group the page is about, with a capital"""
    n = re.sub(r"^(Look|Glitch) (?=\w)", "", n) if n != "Glitch decay" else n
    n = re.sub(r"^cloud (\w)", lambda m: "Cloud: " + m[1].lower(), n)
    n = re.sub(r"^Space glitch (\w)", lambda m: "Room: " + m[1].lower(), n)
    return n[:1].upper() + n[1:]


X0, DX, WID = 2.75, 3.2, 3.07         # the columns (cm)
ROWS = [("enc", 14.35, 1.75), ("enc", 12.45, 1.75), ("enc", 10.55, 1.75), ("fad", 7.45, 3.05), ("but", 5.55, 1.2), ("but", 4.2, 1.2)]
RNAME = ["Encoders\\\\row 1", "Encoders\\\\row 2", "Encoders\\\\row 3", "Faders", "Buttons\\\\row 1", "Buttons\\\\row 2"]


def panel(cells, rows, heads=None, kinds=None):
    """the controller: 8 columns; cells[row][column], rows = what each row does"""
    o = [r"\begin{tikzpicture}[x=1cm,y=1cm,remember picture,overlay,shift={(current page.south west)}]"]
    for c in range(8):
        if heads:
            o.append(rf"\node[head] at ({X0 + DX * c + WID / 2:.2f},16.42) {{{tex(heads[c])}}};")
    for r, (kind, y, h) in enumerate(ROWS):
        o.append(rf"\node[rname] at (1.62,{y + h / 2:.2f}) {{{RNAME[r]}}};")
        for c in range(8):
            x = X0 + DX * c
            text = cells[r][c]
            style = "cell" if text else "none"
            if kinds and kinds[r][c] == "hold":
                style = "holdcell"
            o.append(rf"\draw[{style}] ({x:.2f},{y:.2f}) rectangle ({x + WID:.2f},{y + h:.2f});")
            mid = x + WID / 2
            if kind == "enc":
                o.append(rf"\draw[knob] ({mid:.2f},{y + 1.33:.2f}) circle (0.27); \draw[knob] ({mid:.2f},{y + 1.33:.2f}) -- ++(60:0.27);")
                o.append(rf"\node[lab] at ({mid:.2f},{y + 0.52:.2f}) {{{tex(text) or '–'}}};")
            elif kind == "fad":
                o.append(rf"\draw[knob] ({mid:.2f},{y + 1.25:.2f}) -- ({mid:.2f},{y + 2.8:.2f}); \draw[fcap] ({mid - 0.33:.2f},{y + 1.9:.2f}) rectangle ({mid + 0.33:.2f},{y + 2.2:.2f});")
                o.append(rf"\node[lab] at ({mid:.2f},{y + 0.6:.2f}) {{{tex(text) or '–'}}};")
            else:
                o.append(rf"\node[lab] at ({mid:.2f},{y + h / 2:.2f}) {{{tex(text) or '–'}}};")
                if style == "holdcell":
                    o.append(rf"\node[holdtag] at ({x + WID:.2f},{y + h:.2f}) {{HOLD}};")
    o.append(r"\end{tikzpicture}")
    return "\n".join(o)


def page(no, title, what, cells, rows, tip, heads=None, kinds=None):
    legend = r" \enskip ".join(rf"\mbox{{\textbf{{{n}}}}}~{tex(t)}." for n, t in zip(("Enc.\\,1", "Enc.\\,2", "Enc.\\,3", "Faders", "Buttons\\,1", "Buttons\\,2"), rows))
    jump = ("first" if no <= 8 else "second", (no - 1) % 8 + 1)
    return "\n".join([
        rf"\sheet{{{no}}}{{{tex(title)}}}{{{tex(what)}}}{{Shift + button {jump[1]} of the {jump[0]} row}}",
        panel(cells, rows, heads, kinds),
        rf"\foot{{{legend}}}{{{tex(tip)}}}", r"\clearpage"])


HEAD = r"""\documentclass[11pt]{article}
\usepackage[a4paper,landscape,margin=1.5cm]{geometry}
\usepackage{fontspec,xcolor,tikz,multicol,array,enumitem,tabularx,ragged2e}
\setmainfont{IBMPlexSansCondensed-Regular.ttf}[Path=FONTS/,BoldFont=IBMPlexSansCondensed-SemiBold.ttf,ItalicFont=RysumFell-Italic.ttf]
\newfontfamily\fell{RysumFell-Roman.ttf}[Path=FONTS/]
\newfontfamily\frak{UnifrakturMaguntia-Book.ttf}[Path=FONTS/]
\definecolor{rubric}{HTML}{A03A24}\definecolor{soft}{HTML}{F1EEE7}\definecolor{line}{HTML}{8A867C}
\pagestyle{empty}\setlength\parindent{0pt}\setlength\parskip{5pt}\setlist{nosep,leftmargin=1.2em,itemsep=3pt}
\tikzset{cell/.style={draw=line,line width=.5pt,rounded corners=2pt},none/.style={draw=line!45,line width=.3pt,rounded corners=2pt,dashed},
 holdcell/.style={draw=rubric,line width=1.1pt,fill=soft,rounded corners=2pt},knob/.style={draw=black!70,line width=.8pt},
 fcap/.style={draw=black!70,fill=white,line width=.8pt},lab/.style={align=center,text width=2.85cm,execute at begin node=\hyphenpenalty10000\exhyphenpenalty10000,font=\fontsize{11}{11.8}\selectfont},
 head/.style={align=center,text width=2.9cm,font=\bfseries\fontsize{11}{12}\selectfont},
 rname/.style={align=center,text width=1.9cm,text=rubric,font=\fontsize{9}{10}\selectfont},
 holdtag/.style={anchor=north east,inner sep=1.5pt,text=rubric,font=\bfseries\fontsize{6}{6}\selectfont}}
\newcommand\sheet[4]{\begin{tikzpicture}[remember picture,overlay,shift={(current page.south west)}]
 \node[anchor=base west,text=rubric,font=\frak\fontsize{38}{38}\selectfont] at (1.4,19.0) {#1};
 \node[anchor=base west,font=\fell\fontsize{27}{27}\selectfont] at (3.0,19.0) {#2};
 \node[anchor=base east,text=black!65,font=\fontsize{10}{10}\selectfont] at (28.27,19.0) {#4};
 \node[anchor=north west,text width=26.7cm,font=\fontsize{12}{14}\selectfont] at (1.33,18.55) {#3};
 \draw[line,line width=.5pt] (1.4,17.3) -- (28.27,17.3);\end{tikzpicture}}
\newcommand\foot[2]{\begin{tikzpicture}[remember picture,overlay,shift={(current page.south west)}]
 \node[anchor=north west,text width=26.8cm,align=left,font=\fontsize{10.5}{13}\selectfont] at (1.33,3.85) {#1};
 \node[anchor=north west,text width=26.8cm,align=left,font=\fontsize{11}{13}\selectfont] at (1.33,2.1) {\textcolor{rubric}{\textbf{Try this:}} #2};\end{tikzpicture}}
\newcommand\ttl[1]{{\fell\fontsize{27}{30}\selectfont #1\par}\vspace{2pt}{\color{line}\hrule height .5pt}\vspace{10pt}}
\newcommand\sub[1]{\par\vspace{6pt}{\color{rubric}\bfseries\fontsize{13}{15}\selectfont #1\par}\vspace{2pt}}
\renewcommand\emph[1]{“#1”}
\begin{document}\fontsize{12.5}{16}\selectfont
"""


def build(data):
    pages, sheets = [], []
    for no in range(1, 13):
        d = data[no - 1]
        what, rows, tip = TEXT[no]
        order = list(range(8, 32)) + list(range(0, 8)) + list(range(32, 48))      # encoders, faders, buttons
        cells, kinds = [[] for _ in range(6)], [[] for _ in range(6)]
        # (a page whose columns are the stops says so above them)
        heads = STOPS if no <= 7 else None
        for n, i in enumerate(order):
            c, r = d["controls"][i], n // 8
            col = n % 8
            names = c["params"]
            name = c["name"] or (names[0] if names else "")
            if not c["name"] and heads:
                name = short(name, [STOPS[col]])
            if no == 8:
                name = short(name, STOPS)
                if r == 4:
                    name = STOPS[col]
                elif i == 40:
                    name = "This stop on / off"
            if r == 4 and no != 8:
                name = STOPS[col]
            if not c["name"] and r == 5 and c["toggle"] and no in (3, 8, 10) and c["ids"] and not c["ids"][0].startswith("stop"):
                name += " on / off" if len(name) < 22 else ""
            cells[r].append(nice(name))
            kinds[r].append("hold" if c["hold"] or "Magnet" in name else "")
        title = d["page"]
        pages.append((no, title, what))
        sheets.append(page(no, title, what, cells, rows, tip, heads, kinds))
    pages.append((13, data[12]["page"], "The timeline: lanes on the faders, the clock, the chosen point and lane on the encoders."))
    sheets.append(page(13, data[12]["page"], "The timeline. Left hand on the faders, right hand on the buttons; the same lane and point are chosen here and on screen.",
                       P13, ["Clock and view", "The chosen point", "The chosen lane", "The lanes: held, a lane gives way to your hand; while recording it is written",
                             "Choose a lane (or mute, arm, solo, see the next sheet)", "Points, markers, loop, undo"],
                       "Record, Play, then move a fader: a lane writes itself. Undo with the last button and do it again."))
    return pages, sheets


def main():
    data = json.loads((OUT / "mapping.json").read_text(encoding="utf-8"))
    pages, sheets = build(data)
    res = (ROOT / "plugin" / "resources").as_posix()
    o = [HEAD.replace("FONTS", res)]
    # ---- the cover
    o.append(r"""\vspace*{-0.6cm}{\frak\fontsize{66}{66}\selectfont Rysum}\hfill\raisebox{8pt}{\fell\fontsize{23}{26}\selectfont on the Novation Launch Control XL 3}\par
\vspace{8pt}{\color{line}\hrule height .5pt}\vspace{12pt}
\begin{minipage}[t]{0.56\textwidth}\sub{The pages}\renewcommand\arraystretch{1.32}
\begin{tabularx}{\textwidth}{@{}>{\bfseries\color{rubric}}r@{\enskip}>{\bfseries}p{3.1cm}>{\RaggedRight\arraybackslash}X@{}}""")
    brief = {1: "stops, wind, volume, the main switches", 2: "breath, leaks, tremulant of each stop", 3: "grain clouds: amount, width, size", 4: "grain clouds: density, scatter, random pitch",
             5: "speech, overtones, repeats", 6: "figure, speed and depth of the motion", 7: "distance, height, size", 8: "32 controls for the one stop you choose",
             9: "eight macros on the faders", 10: "reverb, room, effects of the whole organ", 11: "broken pipes, room and picture", 12: "light, weather, choreography", 13: "the timeline: record and edit movements"}
    for no, title, _ in pages:
        o.append(rf"{no} & {tex(title)} & {brief[no]} \\")
    o.append(r"""14--16 & free & for your own assignments (last sheet) \\ \end{tabularx}\end{minipage}\hfill
\begin{minipage}[t]{0.40\textwidth}\sub{Get going}
\begin{enumerate}
\item Plug the Launch Control in by USB. Close Novation Components, and in Ableton switch it off as a control surface.
\item In Rysum open the tab \textbf{MIDI controls} (German: MIDI-Regler) and choose the preset \textbf{Novation Launch Control XL 3} at the top of the list.
\item The line under the button at the top right says \emph{connected}, and the device's screen shows \emph{Rysum 1/16}.
\item Pull stops with the first row of buttons, raise the faders, play.
\end{enumerate}
\sub{The same nearly everywhere}
\begin{itemize}
\item Each \textbf{column} is a stop, from the left: Praestant 16′, Praestant 8′, Gedackt 8′, Octave 4′, Octave 2′, Sesquialtera, Mixtur, Trompete 8′.
\item The \textbf{big faders} are the stops' wind (not on pages 8, 9 and 13).
\item The \textbf{first row of buttons} pulls the stops (not on pages 8 and 13).
\item A button marked \textcolor{rubric}{\textbf{HOLD}} works only while it is down; let go, and what was there comes back.
\end{itemize}
\sub{Printing}
A4, landscape. All drawings stay sharp on A3 too.
\end{minipage}\clearpage""")
    # ---- how it behaves
    o.append(r"""\ttl{How the controls behave}\begin{multicols}{2}\RaggedRight\fontsize{11.2}{13.8}\selectfont
\sub{Going from page to page}
\begin{itemize}
\item \textbf{Page up / down}: the page before / after.
\item \textbf{Shift + a button} jumps straight to a page: the first row is pages 1--8, the second 9--16. While Shift is held the buttons light up as the pages, the present one brightest.
\end{itemize}
\sub{Encoders}
\begin{itemize}
\item They have no ends and always go on from where the parameter is, also after a patch or a move of the mouse.
\item \textbf{Shift} makes them ten times finer.
\item Their light shows how far up the parameter is.
\end{itemize}
\sub{Faders}
\begin{itemize}
\item They have no motors. After a patch or a change of page a fader does nothing until it reaches the parameter's value, so nothing jumps.
\item Until then the screen shows the value and which way to go: \textbf{\textasciicircum} up, \textbf{v} down.
\end{itemize}
\sub{Buttons}
\begin{itemize}
\item Bright: on. Dim: off, or a button to hold.
\item \textcolor{rubric}{\textbf{HOLD}} buttons keep a value while they are down and then give back what was.
\end{itemize}
\sub{The screen}
\begin{itemize}
\item It shows the stop or group, the parameter, and its value in Rysum's own units, as soon as you touch something.
\end{itemize}
\columnbreak
\sub{Track left / right}
\begin{itemize}
\item Page 8: the stop before / after. Page 13: the lane before / after.
\end{itemize}
\sub{Play and Record}
{\renewcommand\arraystretch{1.35}\begin{tabularx}{\linewidth}{@{}>{\bfseries}p{2.6cm}>{\RaggedRight\arraybackslash}X>{\RaggedRight\arraybackslash}X@{}}
 & \textbf{on every other page} & \textbf{on page 13} \\ \hline
Record & start a new recording, end it & automation recording on / off \\
Shift + Record & play along to the chosen recording & change between \emph{touch} and \emph{latch} \\
Play & play the chosen recording, stop & start and stop the timeline's clock \\
Shift + Play & go to its start & go to the start (to A while A--B is on) \\ \hline
\end{tabularx}}
\par Record blinks while it waits or counts in. With the host's clock, start in the host.
\sub{If something is not right}
\begin{itemize}
\item \textbf{``Not found''}: check the cable, or try another USB port. Rysum looks again every three seconds.
\item \textbf{``In use''}: another program has the device's second port. Close Components, switch the device off as a control surface in Ableton, and use the link in one Rysum only.
\item \textbf{Lights or screen show something else}: two programs are writing to it. Close the other one.
\item \textbf{A fader does nothing}: it has not met the value yet; follow \textasciicircum{} or v on the screen.
\item \textbf{A page is missing or different}: choose the preset \emph{Novation Launch Control XL 3} once more. What you had is kept as \emph{Previous mapping} (Vorige Zuordnung).
\item \textbf{The buttons of page 12 do nothing}: Rysum's window has to be open.
\end{itemize}
\end{multicols}\clearpage""")
    o += sheets[:9]
    # ---- the macros
    o.append(r"\ttl{Page 9: what each macro takes along}{\renewcommand\arraystretch{1.75}\fontsize{12.5}{15}\selectfont\begin{tabularx}{\textwidth}{@{}>{\leavevmode\color{rubric}\bfseries}p{1.8cm}>{\bfseries}p{4.6cm}>{\RaggedRight\arraybackslash}X@{}}")
    names9 = [data[8]["controls"][i]["name"] for i in range(8)]
    for i, (en, de, does) in enumerate(MACROS):
        n = names9[i]
        o.append(rf"Fader {i + 1} & {tex(n)}{'' if n == de else ' (' + de + ')'} & {tex(does)} \\")
    o.append(r"""\end{tabularx}}\par\vspace{8pt}
\begin{itemize}\item Every parameter goes on from where it is, and all reach the end together.
\item Pulled right down, a macro's parameters are at its lower ends, not where they were before. \textbf{Undo} in Rysum brings that back.
\item The button under a fader throws the macro to its end while you hold it, and gives everything back when you let go.
\item Macros write into the timeline only where a lane is there already.\end{itemize}\clearpage""")
    o += sheets[9:]
    # ---- the timeline, step by step
    o.append(r"""\ttl{Page 13, step by step}\begin{multicols}{2}\RaggedRight
\sub{Record a movement}
\begin{enumerate}\item On page 13 press \textbf{Record}: it blinks while it waits for Play.
\item Press \textbf{Play}. The clock runs.
\item Move a fader. It first has to meet its lane's value (\textasciicircum{} / v on the screen), then it writes while your finger is on it.
\item \textbf{Play} again stops. Listen, and use \textbf{Undo} (last button) if it was not good.\end{enumerate}
In \emph{latch} (Shift + Record) a fader goes on writing until you stop. The encoders and faders of all other pages are recorded in the same way.
\sub{Edit a point}
\begin{enumerate}\item Choose the lane: a button of the first row, or Track left / right.
\item \textbf{Point back / on} (lower buttons 1 and 2) goes from point to point; the clock comes along while it stands.
\item Encoder row 2 changes its time, value, bend and shape. \textbf{Shift} makes it fine.
\item \textbf{Set a point} puts one at the clock, \textbf{Delete} takes the chosen one away.\end{enumerate}
\sub{Loop a passage}
Set \textbf{A} and \textbf{B} with encoders 3 and 4 of the first row, then press \textbf{A--B} (lower button 7).
\columnbreak
\sub{The two buttons beside the rows}
{\renewcommand\arraystretch{1.35}\begin{tabularx}{\linewidth}{@{}>{\bfseries}p{3.4cm}>{\RaggedRight\arraybackslash}X@{}}\hline
Mute / Select & the first row of buttons \textbf{chooses} lanes (blue) or, pressed again, \textbf{mutes} them (green = on) \\
Solo / Arm & the first row \textbf{arms} lanes (red = may be written) or, pressed again, \textbf{solos} them (yellow) \\ \hline\end{tabularx}}
\sub{More than eight lanes}
Track left / right goes to the next lane; from the ninth on, faders and buttons show the next eight.
\sub{The lights of the lower buttons}
White: points and undo. Green: set. Red: delete. Violet: markers. Amber: A--B, bright while it is on.
\sub{Good to know}
\begin{itemize}\item A lane follows its curve again as soon as you let go of its fader.
\item The curve's shapes: curve, step, wave, jitter, stairs. \emph{Rate} and \emph{depth} belong to the wavy ones.
\item With the host's clock (in a DAW), position, tempo, play and markers are the host's.
\end{itemize}\end{multicols}\clearpage""")
    # ---- the user's own
    blank = [[" "] * 8 for _ in range(6)]
    o.append(r"""\ttl{Your own assignments}\begin{multicols}{2}\RaggedRight
\sub{Learn a control}
\begin{enumerate}\item Go to the page you want on the device (14--16 are free, but every page can be changed).
\item In \textbf{MIDI controls} (MIDI-Regler) press \textbf{learn} (lernen) beside a parameter, then move the control.
\item The list calls it, for example, \emph{LC14 Control 3.1}: page 14, row 3, first encoder.
\item \textbf{Save} (Speichern) keeps the whole set under a name of yours.\end{enumerate}
\sub{A macro of your own}
Learn two or more parameters on the same control. It takes all of them along.
\columnbreak
\sub{A button to hold}
Switch \textbf{Button} (Taster) off for the entry and set both ends of its range to the same place. The button holds that value while it is down.
\sub{One stop at a time}
What you learn on page 8 for a parameter of a stop always goes to the stop chosen there.
\sub{Fill in}
The next sheet is an empty page to write on. Print it as often as you like.
\end{multicols}\clearpage""")
    o.append(r"\sheet{\ }{Page \underline{\hspace{1.6cm}}\quad\underline{\hspace{9cm}}}{\ }{}")
    o.append(panel(blank, None).replace("[none]", "[cell]").replace("{ }", "{}"))
    o.append(r"\end{document}")
    with tempfile.TemporaryDirectory() as t:
        f = pathlib.Path(t) / "guide.tex"
        f.write_text("\n".join(o), encoding="utf-8")
        for _ in range(2):
            r = subprocess.run(["xelatex", "-interaction=nonstopmode", "guide.tex"], cwd=t, capture_output=True, text=True, encoding="utf-8", errors="replace")
        log = (pathlib.Path(t) / "guide.log").read_text(encoding="utf-8", errors="replace")
        for bad in re.findall(r"(^! .*|^Missing character.*|^Overfull \\\w+ .*)", log, re.M)[:20]:
            print(bad)
        if r.returncode and not (pathlib.Path(t) / "guide.pdf").exists():
            sys.exit(r.stdout[-2000:])
        shutil.copy(pathlib.Path(t) / "guide.pdf", OUT / "Rysum-Launch-Control-XL3.pdf")
        print("written:", OUT / "Rysum-Launch-Control-XL3.pdf", re.findall(r"Output written.*?\((\d+) pages", log))


if __name__ == "__main__":
    main()
