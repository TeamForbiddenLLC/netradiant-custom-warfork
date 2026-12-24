"""Sends what q3map2 reports (tools/quake3/common/inout.cpp) to the listening editor: feedback.py HOST:PORT"""
import socket, struct, sys, time

nodes = [
	'<?xml version="1.0"?><q3map_feedback version="1">',
	'<message level="1">feedback begins\n</message>',
	'<select level="2">Entity 0, Brush 1: test of a brush<brush>0 1</brush></select>',
	'<pointmsg level="3">test of a point<point>-64 224 32</point></pointmsg>',
	# a long node comes in several packets
	'<windingmsg level="3">test of a winding<winding>5 (-256 128 0)(-128 128 0)(-128 224 ',
	'64)(-192 288 64)(-256 224 0)</winding></windingmsg>',
	'<polyline><point>-300 -300 32\n</point><point>300 -300 32\n</point><point>300 -200 100\n</point></polyline>',
]
host, port = sys.argv[1].split(':')
with socket.create_connection((host, int(port))) as s:
	for node in nodes:
		s.sendall(struct.pack('<i', len(node)) + node.encode())
	time.sleep(.3)
