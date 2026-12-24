#pragma once

#include <cstddef>

#define KB_TO_BYTE ( 1024 )
#define MB_TO_BYTE ( 1024 * KB_TO_BYTE )

#define ARRAY_COUNT( array ) ( sizeof( array ) / sizeof( ( array )[0] ) )
#define ALIGN_TO( size, alignment ) ( ( ( size ) + ( alignment ) - 1 ) & ~( ( alignment ) - 1 ) )

/// \brief Returns the object which contains \p ptr as its member \p member.
template<class P, class M>
P* hpl_container_of( M* ptr, const M P::* member ){
	const size_t offset = reinterpret_cast<size_t>( &( reinterpret_cast<P*>( 0 )->*member ) );
	return reinterpret_cast<P*>( reinterpret_cast<char*>( ptr ) - offset );
}
