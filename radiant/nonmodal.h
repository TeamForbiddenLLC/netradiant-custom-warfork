#pragma once

/// \file
/// \brief Fields of tool windows that show a property of the selection and change it.
///
/// The value is applied by Return, also if it was not changed, as not everything that is selected necessarily has it, and when an edited field
/// loses the focus. Escape brings the shown value back. The fields don't use the shortcuts of undo and redo: those of the editor are more useful.

#include "ui/ui.h"

#include <functional>
#include <memory>
#include <string>

class NonModalEntry
{
	std::string m_text;
	bool m_edited{};
	std::function<void()> m_apply, m_cancel;
public:
	/// \param apply,cancel run outside of the build function
	NonModalEntry( std::function<void()> apply, std::function<void()> cancel ) : m_apply( std::move( apply ) ), m_cancel( std::move( cancel ) ){
	}
	const std::string& text() const {
		return m_text;
	}
	void setText( std::string text ){
		m_text = std::move( text );
		m_edited = false;
	}
	/// \param name unique in the window
	void build( ui::Ui& ui, const char* name, const ui::Rect& rect, const ui::FieldOptions& options = {} );
};

/// \brief Number with a range and steps. Rounds and wraps like QDoubleSpinBox, so that the same texture coordinates result.
class SpinValue
{
	double m_min, m_max;
	int m_decimals;
	double m_step;
	bool m_wrap;
	double m_value{};
public:
	SpinValue( double min, double max, double value, int decimals, double step, bool wrap ) : m_min( min ), m_max( max ), m_decimals( decimals ), m_step( step ), m_wrap( wrap ){
		set( value );
	}
	double value() const {
		return m_value;
	}
	double min() const {
		return m_min;
	}
	double max() const {
		return m_max;
	}
	double step() const {
		return m_step;
	}
	void setStep( double step ){
		if ( step >= 0 ) {
			m_step = step;
		}
	}
	void set( double value );
	/// \param factor of the size of the steps
	void stepBy( int steps, double factor = 1 );
	std::string text() const;
};

class NonModalSpinner
{
	SpinValue m_value;
	std::string m_text;
	bool m_edited{};
	bool m_select{}; ///< the text was replaced
	bool m_dragging{};
	int m_dragged{}; ///< rest of the distance
	float m_wheel{}; ///< rest of the rotation
	std::function<void()> m_apply, m_cancel;
	int m_repeatSteps{};
	struct Repeat;
	std::shared_ptr<Repeat> m_repeat;

	void show();
	void stepBy( int steps, double factor );
public:
	/// \param apply,cancel run outside of the build function; may be null
	NonModalSpinner( double min, double max, double value, int decimals, double step, bool wrap = false, std::function<void()> apply = {}, std::function<void()> cancel = {} );
	/// \brief The shown value, also while it is being edited.
	double value() const {
		return m_value.value();
	}
	void setValue( double value );
	void setSingleStep( double step ){
		m_value.setStep( step );
	}
	/// \param name unique in the window
	/// \param label place of the name, null if there is none. Dragging it changes the value
	void build( ui::Ui& ui, const char* name, const ui::Rect& rect, const ui::Rect* label = nullptr );
};
