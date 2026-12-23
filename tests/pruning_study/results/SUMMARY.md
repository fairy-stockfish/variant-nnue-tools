# Pruning-Studie: Kurzfassung (12 Varianten)

Varianten: chess, 3check, crazyhouse, shogi, xiangqi, atomic, kingofthehill, antichess, racingkings, janggi, capablanca, seirawan.

**Fazit:** Das bisherige Generator-Default bleibt die beste Wahl: Shallow-Depth-Pruning nur an PV-Knoten aus (`PruneAtShallowDepth=false`), alle anderen Techniken an.

**Nicht abschalten:**
- `lmr`, `rfp`, `qs`: Abschalten kostet bei gleicher Rechenzeit in fast allen Varianten Qualität.
- `nmp`, `lmp`, `se`: etwas schwächer, aber ebenfalls besser, wenn sie an bleiben.
- Ganze Gruppen (`shallow`, `early`, `all`): schadet am meisten.

**Egal:** `hist`, `fut`, `see`, `probcut`, `iir`. Abschalten bringt weder Qualität noch Tempo.

**Budget-Regel:** Bei sehr wenigen Knoten (unter 5.000) hilft Abschalten manchmal ein wenig. Ab etwa 20.000 Knoten schadet es überall. Mehr Knoten verbessern die Labels deutlich stärker als jede Pruning-Änderung.

**Shallow-Depth-Pruning an PV-Knoten:** Bei kleinen Budgets ist Abschalten klar besser, bei großen Budgets etwa gleich gut wie Anlassen.

**Mögliche Ausnahmen (nicht sicher bestätigt):** Bei atomic und racingkings könnte `SearchDisable=qs` bei kleinen Budgets helfen.

**Code:** Defaults unverändert lassen. Die Option `SearchDisable` ist als Werkzeug für Tuning pro Variante sinnvoll.

**Einschränkungen:** Nur klassische Eval, 1.500 Stellungen pro Variante. Makruk, Horde, Minishogi und Duck fehlen. Ausführliche Tabellen liegen nur für chess und 3check vor (`chess/`, `3check/`).
