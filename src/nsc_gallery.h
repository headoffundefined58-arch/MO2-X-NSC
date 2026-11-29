#pragma once

#include <QDialog>
#include <QString>

class NscGalleryDialog : public QDialog
{
  Q_OBJECT

public:
  explicit NscGalleryDialog(const QString& modsDir, const QString& modlistPath,
                            QWidget* parent = nullptr);

private slots:
  void refresh();

private:
  QString m_modsDir;
  QString m_modlistPath;
};
