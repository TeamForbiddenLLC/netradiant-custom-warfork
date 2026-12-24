/// \file
/// \brief Window with every widget. Usage: ui-demo <data directory with trailing slash>

#include "demo.h"
#include "shell/shell.h"

#include "stream/textstream.h"
#include "itextstream.h"

#include <cstdio>

class StdioOutputStream : public TextOutputStream
{
	FILE* m_file;
public:
	explicit StdioOutputStream( FILE* file ) : m_file( file ){
	}
	std::size_t write( const char* buffer, std::size_t length ) override {
		return fwrite( buffer, 1, length, m_file );
	}
};

int main( int argc, char* argv[] ){
	StdioOutputStream out( stdout ), err( stderr );
	GlobalOutputStream::instance().setOutputStream( out );
	GlobalWarningStream::instance().setOutputStream( err );
	GlobalErrorStream::instance().setOutputStream( err );
	if ( argc != 2 ) {
		fprintf( stderr, "usage: %s <data directory with trailing slash>\n", argv[0] );
		return 1;
	}
	shell::Shell shell;
	if ( !shell.init( "UI demo", 1100, 720, argv[1] ) ) {
		return 1;
	}
	{
		Demo demo( shell.ui(), shell.renderer() );
		demo.quit = [&]{ shell.quit(); };
		demo.openFile = [&]{
			const auto files = shell.openFiles( "Open", "", { { "Maps", "map" }, { "All files", "*" } } );
			demo.status = files.empty() ? "Cancelled" : files[0];
		};
		shell.ui().onKey = [&]( ui::Key key, bool down ){
			demo.status = key.toString() + ( down ? " pressed" : " released" );
			shell.ui().requestRedraw();
			return true;
		};
		shell.setBuild( [&]{ demo.build(); } );
		shell.run();
		shell.setBuild( nullptr );
	}
	shell.shutdown();
	return 0;
}
