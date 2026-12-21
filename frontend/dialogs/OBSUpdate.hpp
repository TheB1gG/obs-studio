#pragma once

#include <QDialog>

class Ui_OBSUpdate;

class OBSUpdate : public QDialog {
	Q_OBJECT

public:
	enum ReturnVal { No, Yes, Skip };

	OBSUpdate(QWidget *parent, bool manualUpdate, const QString &text);

	/* The release of this fork is published as an archive on the release page,
	 * and this build does not install it yet: say what the button actually
	 * does instead of promising an update it cannot perform. */
	void setReleasePageMode();

public slots:
	void on_yes_clicked();
	void on_no_clicked();
	void on_skip_clicked();
	virtual void accept() override;
	virtual void reject() override;

private:
	std::unique_ptr<Ui_OBSUpdate> ui;
};
