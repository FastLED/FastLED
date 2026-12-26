import { CloseIcon } from './icons.tsx';
import { useEffect, useRef } from 'react';
import { SHORTCUTS } from './shortcuts.ts';

export interface ShortcutsModalProps {
  open: boolean;
  onClose: () => void;
}

/** The keyboard shortcut cheat sheet, opened with `?`. */
export function ShortcutsModal({ open, onClose }: ShortcutsModalProps) {
  const dialogRef = useRef<HTMLDialogElement | null>(null);

  useEffect(() => {
    const dlg = dialogRef.current;
    if (!dlg) {
      return;
    }
    if (open && !dlg.open) {
      dlg.showModal();
    } else if (!open && dlg.open) {
      dlg.close();
    }
  }, [open]);

  return (
    <dialog
      id="shortcuts-dialog"
      ref={dialogRef}
      className="fl-dialog"
      aria-labelledby="shortcuts-title"
      onCancel={(e) => {
        e.preventDefault();
        onClose();
      }}
      onClick={(e) => {
        if (e.target === dialogRef.current) {
          onClose();
        }
      }}
    >
      <div className="fl-dialog-header">
        <h2 id="shortcuts-title" className="fl-dialog-title">
          Keyboard Shortcuts
        </h2>
        <button type="button" className="fl-btn icon-only" aria-label="Close shortcuts" onClick={onClose}>
          <CloseIcon />
        </button>
      </div>
      <div className="fl-dialog-body">
        <table className="fl-shortcuts-table">
          <tbody>
            {SHORTCUTS.map((shortcut) => (
              <tr key={shortcut.action}>
                <th scope="row">
                  {shortcut.keys.map((key, index) => (
                    <span key={key}>
                      {index > 0 && <span className="fl-shortcut-or"> or </span>}
                      <kbd>{key}</kbd>
                    </span>
                  ))}
                </th>
                <td>{shortcut.action}</td>
              </tr>
            ))}
          </tbody>
        </table>
        <p className="fl-shortcuts-note">
          Shortcuts are ignored while you type in a text field or in the terminal.
        </p>
      </div>
    </dialog>
  );
}
