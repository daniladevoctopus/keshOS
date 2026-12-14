# System languages

Open **Settings → Language** to choose **English**, **Українська**, or **Русский**. Settings saves the choice in .cookie-language in the account's home directory. English is used for new accounts, missing or invalid preferences, and the first-run screen. The sign-in screen uses the selected account's language. Settings and the Harp desktop update in place. Reopen other running applications to use the new language.

Press **Ctrl+Alt+Space** to cycle the English, Ukrainian, and Russian keyboard layouts in Harp. The clock area and sign-in screen show the active layout. Sign-in starts with the English layout so existing passwords stay usable. The layout and interface language are independent.

Harp, built-in graphical applications, and Console accept UTF-8 text. The shipped Inter and JetBrains Mono fonts cover the supported Cyrillic alphabets. Account login names, executable names, and protected account paths retain the existing ASCII rules. Display names can use Cyrillic.

The graphical applications translate their own interface strings. Shell and KPM diagnostics, third-party application text, and early boot messages can still appear in English. The low-level framebuffer terminal uses CP437. Use a UTF-8 console to display the translated installer output.

The disk installer accepts **install_keshos --language en**, **--language uk**, and **--language ru**. The disk confirmation always requires YES. Standard installation keeps Limine for BIOS and UEFI. Go-Go! is provided separately.

The catalog is **userland/locales.tsv** and is copied into **/usr/share/keshos** when Harp is installed. Each data row contains English, Ukrainian, and Russian fields separated by tabs. Use unique English keys. Translations of format strings must preserve their format specifiers in order.
