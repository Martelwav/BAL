#pragma once

#include "UiCommon.h"

namespace bal::ui
{
    /** Mises à jour : lit le fichier de version publié sur le site French AV
        (https://martelwav.github.io/french-av/updates/bal.json), compare avec la version en cours et
        propose de télécharger puis lancer l'installeur.

        Format : { "app":"bal", "version":"1.8.4", "date":"…", "notes_url":"…", "notes_fr":"…", "notes_en":"…",
                   "downloads": { "windows":"…", "mac":"…", "mac-arm64":"…", "mac-x64":"…" } } */
    namespace updater
    {
        inline const char* feedUrl = "https://martelwav.github.io/french-av/updates/bal.json";

        struct Info
        {
            bool ok = false;
            juce::String error, version, date, notes, notesUrl, download;
        };

        /** Compare deux versions « 1.8.10 » / « 1.8.4 » champ par champ (numérique). */
        inline int compareVersions (const juce::String& a, const juce::String& b)
        {
            auto pa = juce::StringArray::fromTokens (a.trim().trimCharactersAtStart ("vV"), ".", {});
            auto pb = juce::StringArray::fromTokens (b.trim().trimCharactersAtStart ("vV"), ".", {});
            for (int i = 0; i < juce::jmax (pa.size(), pb.size()); ++i)
            {
                const int x = i < pa.size() ? pa[i].getIntValue() : 0, y = i < pb.size() ? pb[i].getIntValue() : 0;
                if (x != y) return x < y ? -1 : 1;
            }
            return 0;
        }

        /** Téléchargements acceptés : uniquement depuis les dépôts / le site de French AV, en HTTPS. */
        inline bool isTrustedDownload (const juce::String& url)
        {
            const juce::URL u (url);
            const auto host = u.getDomain().toLowerCase();
            return url.startsWithIgnoreCase ("https://")
                   && ((host == "github.com" && u.getSubPath().startsWithIgnoreCase ("Martelwav/"))
                       || host == "martelwav.github.io");
        }

        inline juce::String platformKey()
        {
           #if JUCE_WINDOWS
            return "windows";
           #elif JUCE_MAC
            #if JUCE_ARM
             return "mac-arm64";
            #else
             return "mac-x64";
            #endif
           #else
            return "linux";
           #endif
        }

        inline Info parse (const juce::String& json)
        {
            Info info;
            const auto js = juce::JSON::parse (json);
            if (! js.isObject() || js["version"].toString().isEmpty()) { info.error = BAL_TR ("réponse du site illisible"); return info; }
            info.ok = true;
            info.version = js["version"].toString();
            info.date = js["date"].toString();
            info.notesUrl = js["notes_url"].toString();
            info.notes = (isEnglish() && js["notes_en"].toString().isNotEmpty()) ? js["notes_en"].toString() : js["notes_fr"].toString();
            const auto d = js["downloads"];
            for (auto key : { platformKey(), juce::String (platformKey().startsWith ("mac") ? "mac" : "") })
                if (key.isNotEmpty() && d[juce::Identifier (key)].toString().isNotEmpty()) { info.download = d[juce::Identifier (key)].toString(); break; }
            if (info.download.isNotEmpty() && ! isTrustedDownload (info.download)) info.download = {};
            return info;
        }

        /** Téléchargement de l'installeur avec barre de progression (annulable). */
        class DownloadWindow : public juce::ThreadWithProgressWindow
        {
        public:
            DownloadWindow (const juce::String& u, const juce::File& d)
                : ThreadWithProgressWindow (BAL_TR ("Téléchargement de la mise à jour…"), true, true), url (u), dest (d) {}

            void run() override
            {
                download();
                // échec ou annulation : pas de fichier à moitié téléchargé laissé sur le disque
                if (cancelled || error.isNotEmpty()) partFile().deleteFile();
            }

            juce::File partFile() const { return dest.getSiblingFile (dest.getFileName() + ".part"); }

            void download()
            {
                int status = 0;
                auto opts = juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress)
                                .withConnectionTimeoutMs (15000).withStatusCode (&status).withNumRedirectsToFollow (10);
                auto in = juce::URL (url).createInputStream (opts);
                if (in == nullptr || (status != 0 && status >= 400)) { error = BAL_TR ("téléchargement impossible (HTTP ") + juce::String (status) + ")"; return; }
                const auto total = in->getTotalLength();
                auto tmp = partFile();
                tmp.deleteFile();
                {
                    juce::FileOutputStream out (tmp);
                    if (! out.openedOk()) { error = BAL_TR ("impossible d'écrire ") + tmp.getFullPathName(); return; }
                    juce::HeapBlock<char> buf (65536);
                    juce::int64 done = 0;
                    while (! in->isExhausted())
                    {
                        if (threadShouldExit()) { cancelled = true; return; }
                        const int n = in->read (buf, 65536);
                        if (n <= 0) break;
                        if (! out.write (buf, (size_t) n)) { error = BAL_TR ("impossible d'écrire ") + tmp.getFullPathName(); return; }
                        done += n;
                        setProgress (total > 0 ? (double) done / (double) total : -1.0);
                        setStatusMessage (juce::String (done / 1048576.0, 1) + (total > 0 ? " / " + juce::String (total / 1048576.0, 1) : juce::String()) + " Mo");
                    }
                    out.flush();
                    if (out.getStatus().failed()) { error = BAL_TR ("impossible d'écrire ") + tmp.getFullPathName(); return; }
                    if (total > 0 && done != total) { error = BAL_TR ("téléchargement incomplet"); return; }
                    if (done < 100000) { error = BAL_TR ("fichier reçu trop petit : ce n'est pas un installeur"); return; }
                }
                dest.deleteFile();
                if (! tmp.moveFileTo (dest)) error = BAL_TR ("impossible d'écrire ") + dest.getFullPathName();
            }

            void threadComplete (bool userPressedCancel) override
            {
                finish (userPressedCancel);
                delete this;   // dernier appel de JUCE sur cet objet : suppression sûre ici
            }

        private:
            void finish (bool userPressedCancel)
            {
                if (userPressedCancel || cancelled) return;
                if (error.isNotEmpty())
                {
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, BAL_TR ("Mise à jour"), BAL_TR ("Échec : ") + error);
                    return;
                }
               #if JUCE_WINDOWS
                juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::InfoIcon, BAL_TR ("Mise à jour"),
                    BAL_TR ("L'installeur est prêt. BAL va se fermer (en proposant d'enregistrer la session) et l'installation va démarrer."),
                    BAL_TR ("Installer maintenant"), BAL_TR ("Plus tard"), nullptr,
                    juce::ModalCallbackFunction::create ([f = dest] (int r)
                    {
                        if (r == 0) { f.revealToUser(); return; }
                        if (f.startAsProcess()) juce::JUCEApplication::getInstance()->systemRequestedQuit();
                    }));
               #else
                dest.startAsProcess();   // macOS : ouvre l'image disque
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, BAL_TR ("Mise à jour"),
                    BAL_TR ("L'image disque est ouverte : quittez BAL, puis glissez « La Boite A Live » dans Applications pour remplacer l'ancienne version.\nFichier : ")
                    + dest.getFullPathName());
               #endif
            }

            juce::String url, error;
            juce::File dest;
            bool cancelled = false;
        };

        inline void offer (const Info& info)
        {
            const auto current = juce::String (BAL_VERSION_STRING);
            if (compareVersions (info.version, current) <= 0)
            {
                juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, BAL_TR ("Mise à jour"),
                    BAL_TR ("BAL est à jour (version ") + current + ").");
                return;
            }
            juce::String msg = BAL_TR ("La version ") + info.version + BAL_TR (" est disponible (vous avez la ") + current + ").";
            if (info.date.isNotEmpty()) msg << "  " << info.date;
            if (info.notes.isNotEmpty()) msg << "\n\n" << info.notes.substring (0, 1200);
            auto* w = new juce::AlertWindow (BAL_TR ("Mise à jour disponible"), msg, juce::MessageBoxIconType::InfoIcon);
            const bool canInstall = info.download.isNotEmpty() && platformKey() != "linux";
            if (canInstall) w->addButton (BAL_TR ("Mettre à jour"), 1, juce::KeyPress (juce::KeyPress::returnKey));
            if (info.notesUrl.isNotEmpty()) w->addButton (BAL_TR ("Voir sur le site"), 2);
            w->addButton (BAL_TR ("Plus tard"), 0, juce::KeyPress (juce::KeyPress::escapeKey));
            w->enterModalState (true, juce::ModalCallbackFunction::create ([info] (int r)
            {
                if (r == 2) { juce::URL (info.notesUrl).launchInDefaultBrowser(); return; }
                if (r != 1) return;
                const auto name = juce::URL (info.download).getFileName();
               #if JUCE_WINDOWS
                const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory);
               #else
                const auto dir = juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Downloads");
               #endif
                dir.createDirectory();
                const auto base = juce::File::createLegalFileName (name.isNotEmpty() ? name : juce::String ("BAL-Setup"));
                const auto dest = dir.getChildFile (base.upToLastOccurrenceOf (".", false, false) + "-" + info.version
                                                    + base.fromLastOccurrenceOf (".", true, false));
                auto* dl = new DownloadWindow (info.download, dest);
                dl->launchThread();   // se supprime à la fin (threadComplete)
            }), true);
        }

        /** Vérifie en tâche de fond, puis affiche le résultat (thread message). */
        inline void checkNow()
        {
            juce::Thread::launch ([]
            {
                int status = 0;
                const juce::URL url (juce::String (feedUrl) + "?t=" + juce::String (juce::Time::currentTimeMillis()));   // pas de cache
                auto in = url.createInputStream (juce::URL::InputStreamOptions (juce::URL::ParameterHandling::inAddress)
                                                     .withConnectionTimeoutMs (8000).withStatusCode (&status).withNumRedirectsToFollow (5));
                Info info;
                if (in == nullptr) info.error = BAL_TR ("site injoignable (pas de connexion Internet ?)");
                else if (status >= 400) info.error = "HTTP " + juce::String (status);
                else info = parse (in->readEntireStreamAsString());
                juce::MessageManager::callAsync ([info]
                {
                    if (! info.ok)
                        juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, BAL_TR ("Mise à jour"),
                            BAL_TR ("Impossible de vérifier les mises à jour : ") + info.error);
                    else offer (info);
                });
            });
        }
    }
}
