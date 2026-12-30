import { useLocale } from '../locale'
import type { Rule } from '../core/types'
import { Modal } from './Modal'

interface RulePopupProps {
  rule: Rule
  onEdit: () => void
  onClose: () => void
}

// Read-only view of the grammar rule a token matched, e.g. 被…了 → bị…rồi.
export function RulePopup({ rule, onEdit, onClose }: RulePopupProps) {
  const { t } = useLocale()
  return (
    <Modal
      title={t("Grammar rule")}
      className="rule-popup"
      onClose={onClose}
      footer={(close) => (
        <button className="btn close-popup-btn" onClick={close}>
          {t("Close")}
        </button>
      )}
    >
      <div className="popup-body">
        <table className="rule-table">
          <thead>
            <tr>
              <th />
              <th>{t("Start")}</th>
              <th>{t("End")}</th>
            </tr>
          </thead>
          <tbody>
            <tr>
              <th>{t("Original")}</th>
              <td className="cn-text">{rule.originalStart}</td>
              <td className="cn-text">{rule.originalEnd}</td>
            </tr>
            <tr>
              <th>{t("Translation")}</th>
              <td>{rule.translationStart}</td>
              <td>{rule.translationEnd}</td>
            </tr>
          </tbody>
        </table>
        <button className="btn" onClick={onEdit}>{t("Edit selected text")}</button>
      </div>
    </Modal>
  )
}
