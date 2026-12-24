#pragma once

/// \file
/// \brief The hash functions RI keys its caches with (FNV-1 style, 64 bit).

#include <cstddef>
#include <cstdint>
#include <cstring>

typedef uint64_t hash_t;
inline constexpr hash_t HASH_INITIAL_VALUE = 0xcbf29ce484222325ull;

inline hash_t hash_u32( hash_t hash, uint32_t value ){
	return ( hash * 0x100000001b3ull ) ^ value;
}
inline hash_t hash_u64( hash_t hash, uint64_t value ){
	return hash_u32( hash_u32( hash, uint32_t( value ) ), uint32_t( value >> 32 ) );
}
inline hash_t hash_f32( hash_t hash, float value ){
	uint32_t bits;
	memcpy( &bits, &value, sizeof( bits ) );
	return hash_u32( hash, bits );
}
inline hash_t hash_data( hash_t hash, const void* data, size_t size ){
	const uint8_t* bytes = static_cast<const uint8_t*>( data );
	for ( size_t i = 0; i < size; ++i )
		hash = hash_u32( hash, bytes[i] );
	return hash;
}

/// \brief Returns a different random value on each call.
hash_t hash_random();
