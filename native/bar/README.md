# Anto Island

Barra nativa GTK4 e servizio `org.freedesktop.Notifications`, con un'isola centrale espandibile. Usa il materiale, la palette e i controlli del menu. Il player espanso riusa `widget_media_new` del motore dei widget: copertina, avanzamento, seek e controlli rimangono un componente condiviso.

`anto-bar notifications` apre la cronologia; `anto-bar media` apre il player; `anto-bar toggle`, `anto-bar dnd`, `anto-bar resume` e `anto-bar reload` controllano la barra già in esecuzione. `systemctl --user restart anto-bar.service` riavvia il servizio. Le notifiche passano dal protocollo standard, con azioni, risposte, scadenza, aggiornamento della stessa notifica e Non disturbare anche a tempo.

La cronologia locale conserva fino a 500 notifiche per 30 giorni in `~/.local/share/anto426/notifications/history.sqlite3`, con permessi privati. Le notifiche marcate `transient` non vengono salvate. Il servizio esclude SwayNC e il precedente logger per mantenere un solo gestore delle notifiche.

`python3 scripts/verify_bar.py --output work/bar-check` verifica protocollo, interazioni e layout in una sessione Wayland e D-Bus privata. La prova usa dati sintetici e ripristina il workspace originale. `ANTO_BAR_STYLE` permette di provare un CSS generato senza sostituire quello installato.
