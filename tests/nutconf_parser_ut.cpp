/*
    tests/nutconf.cpp - based on CppUnit unit test example

    Copyright (C)
	2012	Emilien Kia <emilienkia-guest@alioth.debian.org>
	2024-2025	Jim Klimov <jimklimov+nut@gmail.com>

    This program is free software; you can redistribute it and/or modify
    it under the terms of the GNU General Public License as published by
    the Free Software Foundation; either version 2 of the License, or
    (at your option) any later version.

    This program is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with this program; if not, write to the Free Software
    Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
*/

#include "config.h"

// Define to de-activate protection of parsing tool members:
#define UNITEST_MODE 1

#include "nutconf.hpp"
using namespace nut;

#include <string>
#include <algorithm>
using namespace std;

extern "C" {
	extern bool verbose;
}

#include "cppunit-warnings.h"

#include <cppunit/extensions/HelperMacros.h>

class NutConfTest : public CppUnit::TestFixture
{
	CPPUNIT_TEST_SUITE( NutConfTest );
		CPPUNIT_TEST( testUpsdPolicyOptions );
		CPPUNIT_TEST( testOptions );
		CPPUNIT_TEST( testParseCHARS );
		CPPUNIT_TEST( testParseSTRCHARS );
		CPPUNIT_TEST( testParseBoolInt );
		CPPUNIT_TEST( testParseBoolIntStrict );
		CPPUNIT_TEST( testParseToken );
		CPPUNIT_TEST( testParseTokenWithoutColon );
		CPPUNIT_TEST( testGenericConfigParser );
		CPPUNIT_TEST( testUpsmonConfigParser );
		CPPUNIT_TEST( testMonitorRoles );
		CPPUNIT_TEST( testMonitorDestinations );
		CPPUNIT_TEST( testNutConfConfigParser );
		CPPUNIT_TEST( testUpsdConfigParser );
	CPPUNIT_TEST_SUITE_END();

public:
	void setUp() override;
	void tearDown() override;

	void testUpsdPolicyOptions();
	void testOptions();
	void testParseCHARS();
	void testParseSTRCHARS();
	void testParseBoolInt();
	void testParseBoolIntStrict();
	void testParseToken();
	void testParseTokenWithoutColon();

	void testGenericConfigParser();
	void testUpsmonConfigParser();
	void testMonitorRoles();
	void testMonitorDestinations();
	void testNutConfConfigParser();
	void testUpsdConfigParser();
};

// Registers the fixture into the 'registry'
CPPUNIT_TEST_SUITE_REGISTRATION( NutConfTest );


void NutConfTest::setUp()
{
}


void NutConfTest::tearDown()
{
}

void NutConfTest::testOptions()
{
    {
        NutParser parse("Bonjour monde!", NutParser::OPTION_DEFAULT);
		CPPUNIT_ASSERT_EQUAL_MESSAGE("Has parsing options", 0u, parse.getOptions());
		CPPUNIT_ASSERT_MESSAGE("Has OPTION_IGNORE_COLON parsing option", !parse.hasOptions(NutParser::OPTION_IGNORE_COLON));
    }

    {
        NutParser parse("Bonjour monde!", NutParser::OPTION_IGNORE_COLON);
		CPPUNIT_ASSERT_EQUAL_MESSAGE("Has bad parsing options", static_cast<unsigned int>(NutParser::OPTION_IGNORE_COLON), parse.getOptions());
		CPPUNIT_ASSERT_MESSAGE("Has not OPTION_IGNORE_COLON parsing option", parse.hasOptions(NutParser::OPTION_IGNORE_COLON));
    }

}

void NutConfTest::testParseCHARS()
{
    {
        NutParser parse("Bonjour monde!");
        CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find first string 'Bonjour'", string("Bonjour"), parse.parseCHARS());
        CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot get a character ''", ' ', parse.get());
        CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find second string 'monde!'", string("monde!"), parse.parseCHARS());
    }

    {
        NutParser parse("To\\ to");
        CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find escaped string 'To to'", string("To to"), parse.parseCHARS());
    }

    {
        NutParser parse("To\"to");
        CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find escaped string 'To'", string("To"), parse.parseCHARS());
    }

    {
        NutParser parse("To\\\"to");
        CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find escaped string 'To\"to'", string("To\"to"), parse.parseCHARS());
    }

}


void NutConfTest::testParseSTRCHARS()
{
    {
        NutParser parse("Bonjour\"monde!\"");
        CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find first string 'Bonjour'", string("Bonjour"), parse.parseSTRCHARS());
        parse.get();
        CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find second string 'monde!'", string("monde!"), parse.parseSTRCHARS());
    }

    {
        NutParser parse("To to");
        CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find spaced string 'To tue de l’appareil qui se serait malencontreuo'", string("To to"), parse.parseSTRCHARS());
    }

    {
        NutParser parse("To\\\"to");
        CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find quoted-escaped string 'To\"to'", string("To\"to"), parse.parseSTRCHARS());
    }
}

void NutConfTest::testParseBoolInt()
{
	// NOTE: Can not use CPPUNIT_ASSERT_EQUAL() below, requires an assertEqual() method
	BoolInt bi;
	bi.bool01 = true;

	CPPUNIT_ASSERT_MESSAGE("BoolInt should be not 'set()' initially", !(bi.set()));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("Unassigned BoolInt should not be equal to an int",
		CPPUNIT_ASSERT(bi == 0));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("Unassigned BoolInt should not be equal to an int",
		CPPUNIT_ASSERT(bi == 1));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("Unassigned BoolInt should not be equal to a bool",
		CPPUNIT_ASSERT(bi == true));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("Unassigned BoolInt should not be equal to a bool",
		CPPUNIT_ASSERT(bi == false));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("Unassigned BoolInt should not be equal to a string",
		CPPUNIT_ASSERT(bi == "2"));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("Unassigned BoolInt should not be equal to a string",
		CPPUNIT_ASSERT(bi == "on"));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("Unassigned BoolInt should not be equal to a string",
		CPPUNIT_ASSERT(bi == "no"));
/*
	// Actually not "must throw", just returns false for any comparisons - see above
	CPPUNIT_ASSERT_THROW_MESSAGE("Unassigned BoolInt comparisons must throw exceptions (string)",
		if (bi == "1")  {}, std::invalid_argument);
	CPPUNIT_ASSERT_THROW_MESSAGE("Unassigned BoolInt comparisons must throw exceptions (int)",
		if (bi == 1)    {}, std::invalid_argument);
	CPPUNIT_ASSERT_THROW_MESSAGE("Unassigned BoolInt comparisons must throw exceptions (bool)",
		if (bi == true) {}, std::invalid_argument);
*/

	bi = 42;
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be 'set()' after assignment from int", bi.set());
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the int", (bi == 42));
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the string value of int", (bi == "42"));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to another int",
		CPPUNIT_ASSERT(bi == 2));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to a bool",
		CPPUNIT_ASSERT(bi == true));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to a bool",
		CPPUNIT_ASSERT(bi == false));

	bi = true;
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be 'set()' after assignment from bool", bi.set());
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the bool", (bi == true));
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the int value of bool", (bi == 1));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to another bool",
		CPPUNIT_ASSERT(bi == false));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to int value of another bool",
		CPPUNIT_ASSERT(bi == 0));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to another int",
		CPPUNIT_ASSERT(bi == 2));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to old int",
		CPPUNIT_ASSERT(bi == 42));

	bi = false;
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be 'set()' after assignment from bool", bi.set());
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the bool", (bi == false));
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the int value of bool", (bi == 0));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to another bool",
		CPPUNIT_ASSERT(bi == true));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to int value of another bool",
		CPPUNIT_ASSERT(bi == 1));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to another int",
		CPPUNIT_ASSERT(bi == 2));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to old int",
		CPPUNIT_ASSERT(bi == 42));

	bi = "1";
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the int", (bi == 1));
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the int as string", (bi == "1"));
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the bool", (bi == true));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to another bool",
		CPPUNIT_ASSERT(bi == false));
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the bool as string", (bi == "true"));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to another bool as string",
		CPPUNIT_ASSERT(bi == "false"));
	CPPUNIT_ASSERT_THROW_MESSAGE("BoolInt comparison to invalid strings must throw exceptions",
		if (bi == "1.8") {}, std::invalid_argument);

	bi = "-1";
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be 'set()' after assignment from string", bi.set());
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the int", (bi == -1));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to another int",
		CPPUNIT_ASSERT(bi == 2));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to a bool",
		CPPUNIT_ASSERT(bi == true));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to a bool",
		CPPUNIT_ASSERT(bi == false));

	bi = "off";
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be 'set()' after assignment from string", bi.set());
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the bool", (bi == false));
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the int value of bool", (bi == 0));
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the string value of bool", (bi == "off"));
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the string value of bool", (bi == "false"));
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the string value of bool", (bi == "0"));
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the string value of bool", (bi == "no"));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to the string value of another bool",
		CPPUNIT_ASSERT(bi == "yes"));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to the string value of another bool",
		CPPUNIT_ASSERT(bi == "true"));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to the string value of another bool",
		CPPUNIT_ASSERT(bi == "1"));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to the string value of another bool",
		CPPUNIT_ASSERT(bi == "on"));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to the string value of another bool",
		CPPUNIT_ASSERT(bi == "ok"));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to another bool",
		CPPUNIT_ASSERT(bi == true));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to int value of another bool",
		CPPUNIT_ASSERT(bi == 1));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to another int",
		CPPUNIT_ASSERT(bi == 2));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to old int",
		CPPUNIT_ASSERT(bi == 42));

	CPPUNIT_ASSERT_THROW_MESSAGE("BoolInt assignment from invalid strings must throw exceptions",
		(bi = "AbraCadabra"), std::invalid_argument);

	CPPUNIT_ASSERT_THROW_MESSAGE("BoolInt assignment from invalid strings must throw exceptions",
		(bi = "1.5"), std::invalid_argument);

	CPPUNIT_ASSERT_THROW_MESSAGE("BoolInt assignment from invalid strings must throw exceptions",
		(bi = "-3.8"), std::invalid_argument);

	// Standard casing only
	CPPUNIT_ASSERT_THROW_MESSAGE("BoolInt assignment from invalid strings must throw exceptions",
		(bi = "OFF"), std::invalid_argument);

	// Not-strict comparisons: int or string 0/1 values are bools
	std::string s;
	bi << "true";
	s = bi.toString();
	CPPUNIT_ASSERT_MESSAGE("BoolInt should get printed as expected string value", (s == "yes"));

	bi << false;
	s = bi.toString();
	CPPUNIT_ASSERT_MESSAGE("BoolInt should get printed as expected string value", (s == "no"));

	bi << 1;
	s = bi.toString();
	if (verbose)
		std::cerr << "Non-strict? " << bi.bool01 << " : numeric 1 "
				<< "=> (string)'" << s << "' aka (ostream)'" << bi << "'"
				<< std::endl;
	CPPUNIT_ASSERT_MESSAGE("BoolInt should get printed as expected string value (0/1 => bool)", (s == "yes"));

	bi = 0;
	s = bi.toString();
	CPPUNIT_ASSERT_MESSAGE("BoolInt should get printed as expected string value (0/1 => bool)", (s == "no"));

	bi = "1";
	s = bi.toString();
	CPPUNIT_ASSERT_MESSAGE("BoolInt should get printed as expected string value (0/1 => bool)", (s == "yes"));

	bi = "0";
	s = bi.toString();
	CPPUNIT_ASSERT_MESSAGE("BoolInt should get printed as expected string value (0/1 => bool)", (s == "no"));

	bi.clear();
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be not 'set()' after 'clear()", !(bi.set()));
}

void NutConfTest::testParseBoolIntStrict()
{
	// NOTE: Can not use CPPUNIT_ASSERT_EQUAL() below, requires an assertEqual() method
	BoolInt bi;
	bi.bool01 = false;

	CPPUNIT_ASSERT_MESSAGE("BoolInt should be not 'set()' initially", !(bi.set()));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("Unassigned BoolInt should not be equal to an int",
		CPPUNIT_ASSERT(bi == 0));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("Unassigned BoolInt should not be equal to an int",
		CPPUNIT_ASSERT(bi == 1));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("Unassigned BoolInt should not be equal to a bool",
		CPPUNIT_ASSERT(bi == true));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("Unassigned BoolInt should not be equal to a bool",
		CPPUNIT_ASSERT(bi == false));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("Unassigned BoolInt should not be equal to a string",
		CPPUNIT_ASSERT(bi == "2"));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("Unassigned BoolInt should not be equal to a string",
		CPPUNIT_ASSERT(bi == "on"));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("Unassigned BoolInt should not be equal to a string",
		CPPUNIT_ASSERT(bi == "no"));
/*
	// Actually not "must throw", just returns false for any comparisons - see above
	CPPUNIT_ASSERT_THROW_MESSAGE("Unassigned BoolInt comparisons must throw exceptions (string)",
		if (bi == "1")  {}, std::invalid_argument);
	CPPUNIT_ASSERT_THROW_MESSAGE("Unassigned BoolInt comparisons must throw exceptions (int)",
		if (bi == 1)    {}, std::invalid_argument);
	CPPUNIT_ASSERT_THROW_MESSAGE("Unassigned BoolInt comparisons must throw exceptions (bool)",
		if (bi == true) {}, std::invalid_argument);
*/

	bi = 42;
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be 'set()' after assignment from int", bi.set());
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the int", (bi == 42));
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the string value of int", (bi == "42"));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to another int",
		CPPUNIT_ASSERT(bi == 2));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to a bool",
		CPPUNIT_ASSERT(bi == true));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to a bool",
		CPPUNIT_ASSERT(bi == false));

	bi = true;
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be 'set()' after assignment from bool", bi.set());
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the bool", (bi == true));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt (strict) should not be equal to the int value of bool",
		CPPUNIT_ASSERT(bi == 1));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to another bool",
		CPPUNIT_ASSERT(bi == false));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to int value of another bool",
		CPPUNIT_ASSERT(bi == 0));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to another int",
		CPPUNIT_ASSERT(bi == 2));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to old int",
		CPPUNIT_ASSERT(bi == 42));

	bi = false;
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be 'set()' after assignment from bool", bi.set());
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the bool", (bi == false));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt (strict) should not be equal to int value of bool",
		CPPUNIT_ASSERT(bi == 0));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to another bool",
		CPPUNIT_ASSERT(bi == true));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to int value of another bool",
		CPPUNIT_ASSERT(bi == 1));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to another int",
		CPPUNIT_ASSERT(bi == 2));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to old int",
		CPPUNIT_ASSERT(bi == 42));

	bi = "1";
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the int", (bi == 1));
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the int as string", (bi == "1"));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt (strict) should not be equal to the bool",
		CPPUNIT_ASSERT(bi == true));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt (strict) should not be equal to the bool as string",
		CPPUNIT_ASSERT(bi == "true"));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to another bool",
		CPPUNIT_ASSERT(bi == false));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt (strict) should not be equal to the bool as string",
		CPPUNIT_ASSERT(bi == "true"));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to another bool as string",
		CPPUNIT_ASSERT(bi == "false"));
	CPPUNIT_ASSERT_THROW_MESSAGE("BoolInt comparison to invalid strings must throw exceptions",
		if (bi == "1.8") {}, std::invalid_argument);

	bi = "-1";
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be 'set()' after assignment from string", bi.set());
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the int", (bi == -1));
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the string value of int", (bi == "-1"));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to another int",
		CPPUNIT_ASSERT(bi == 2));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to a bool",
		CPPUNIT_ASSERT(bi == true));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to a bool",
		CPPUNIT_ASSERT(bi == false));

	bi = "off";
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be 'set()' after assignment from string", bi.set());
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the bool", (bi == false));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt (strict) should not be equal to the int value of bool",
		CPPUNIT_ASSERT(bi == 0));
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the string value of bool", (bi == "off"));
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the string value of bool", (bi == "false"));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt (strict) should not be equal to the string value of bool (seemingly int)",
		CPPUNIT_ASSERT(bi == "0"));
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be equal to the string value of bool", (bi == "no"));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to the string value of another bool",
		CPPUNIT_ASSERT(bi == "yes"));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to the string value of another bool",
		CPPUNIT_ASSERT(bi == "true"));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to the string value of another bool",
		CPPUNIT_ASSERT(bi == "1"));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to the string value of another bool",
		CPPUNIT_ASSERT(bi == "on"));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to the string value of another bool",
		CPPUNIT_ASSERT(bi == "ok"));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to another bool",
		CPPUNIT_ASSERT(bi == true));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to int value of another bool",
		CPPUNIT_ASSERT(bi == 1));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to another int",
		CPPUNIT_ASSERT(bi == 2));
	CPPUNIT_ASSERT_ASSERTION_FAIL_MESSAGE("BoolInt should not be equal to old int",
		CPPUNIT_ASSERT(bi == 42));

	CPPUNIT_ASSERT_THROW_MESSAGE("BoolInt assignment from invalid strings must throw exceptions",
		(bi = "AbraCadabra"), std::invalid_argument);

	CPPUNIT_ASSERT_THROW_MESSAGE("BoolInt assignment from invalid strings must throw exceptions",
		(bi = "1.5"), std::invalid_argument);

	CPPUNIT_ASSERT_THROW_MESSAGE("BoolInt assignment from invalid strings must throw exceptions",
		(bi = "-3.8"), std::invalid_argument);

	// Standard casing only
	CPPUNIT_ASSERT_THROW_MESSAGE("BoolInt assignment from invalid strings must throw exceptions",
		(bi = "OFF"), std::invalid_argument);

	// Strict comparisons: int or string 0/1 values are int not bool
	std::string s;
	bi << "true";
	s = bi.toString();
	CPPUNIT_ASSERT_MESSAGE("BoolInt should get printed as expected string value", (s == "yes"));

	bi << false;
	s = bi.toString();
	CPPUNIT_ASSERT_MESSAGE("BoolInt should get printed as expected string value", (s == "no"));

	bi << 1;
	s = bi.toString();
	CPPUNIT_ASSERT_MESSAGE("BoolInt should get printed as expected string value (0/1 => int)", (s == "1"));

	bi = 0;
	s = bi.toString();
	CPPUNIT_ASSERT_MESSAGE("BoolInt should get printed as expected string value (0/1 => int)", (s == "0"));

	bi = "1";
	s = bi.toString();
	CPPUNIT_ASSERT_MESSAGE("BoolInt should get printed as expected string value (0/1 => int)", (s == "1"));

	bi << "0";
	s = bi.toString();
	CPPUNIT_ASSERT_MESSAGE("BoolInt should get printed as expected string value (0/1 => int)", (s == "0"));

	bi.clear();
	CPPUNIT_ASSERT_MESSAGE("BoolInt should be not 'set()' after 'clear()", !(bi.set()));
}

void NutConfTest::testParseToken()
{
    static const char* src =
        "Bonjour monde\n"
        "[ceci]# Plouf\n"
        "\n"
        "titi = \"tata toto\"\n"
		"NOTIFYFLAG LOWBATT SYSLOG+WALL\n"
		"::1"
		;
    NutParser parse(src);

//    NutConfigParser::Token tok = parse.parseToken();
//    std::cout << "token = " << tok.type << " - " << tok.str << std::endl;

    CPPUNIT_ASSERT_MESSAGE("Cannot find 1st token 'Bonjour'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_STRING, "Bonjour"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 2nd token 'monde'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_STRING, "monde"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 3th token '\n'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_EOL, "\n"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 4rd token '['", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_BRACKET_OPEN, "["));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 5th token 'ceci'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_STRING, "ceci"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 6th token ']'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_BRACKET_CLOSE, "]"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 7th token ' Plouf'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_COMMENT, " Plouf"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 8th token '\n'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_EOL, "\n"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 9th token 'titi'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_STRING, "titi"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 10th token '='", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_EQUAL, "="));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 11th token 'tata toto'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_QUOTED_STRING, "tata toto"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 12th token '\n'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_EOL, "\n"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 13th token 'NOTIFYFLAG'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_STRING, "NOTIFYFLAG"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 14th token 'LOWBATT'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_STRING, "LOWBATT"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 15th token 'SYSLOG+WALL'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_STRING, "SYSLOG+WALL"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 16th token '\n'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_EOL, "\n"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 17th token ':'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_COLON, ":"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 18th token ':'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_COLON, ":"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 19th token '1'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_STRING, "1"));

}

void NutConfTest::testParseTokenWithoutColon()
{
    static const char* src =
        "Bonjour monde\n"
        "[ceci]# Plouf\n"
        "\n"
        "titi = \"tata toto\"\n"
		"NOTIFYFLAG LOWBATT SYSLOG+WALL\n"
		"::1"
		;
    NutParser parse(src, NutParser::OPTION_IGNORE_COLON);

//    NutConfigParser::Token tok = parse.parseToken();
//    std::cout << "token = " << tok.type << " - " << tok.str << std::endl;

    CPPUNIT_ASSERT_MESSAGE("Cannot find 1st token 'Bonjour'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_STRING, "Bonjour"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 2nd token 'monde'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_STRING, "monde"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 3th token '\n'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_EOL, "\n"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 4rd token '['", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_BRACKET_OPEN, "["));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 5th token 'ceci'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_STRING, "ceci"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 6th token ']'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_BRACKET_CLOSE, "]"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 7th token ' Plouf'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_COMMENT, " Plouf"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 8th token '\n'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_EOL, "\n"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 9th token 'titi'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_STRING, "titi"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 10th token '='", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_EQUAL, "="));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 11th token 'tata toto'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_QUOTED_STRING, "tata toto"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 12th token '\n'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_EOL, "\n"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 13th token 'NOTIFYFLAG'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_STRING, "NOTIFYFLAG"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 14th token 'LOWBATT'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_STRING, "LOWBATT"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 15th token 'SYSLOG+WALL'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_STRING, "SYSLOG+WALL"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 16th token '\n'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_EOL, "\n"));
    CPPUNIT_ASSERT_MESSAGE("Cannot find 17th token '::1'", parse.parseToken() == NutParser::Token(NutParser::Token::TOKEN_STRING, "::1"));

}

void NutConfTest::testGenericConfigParser()
{
	static const char* src =
		"glovar1 = toto\n"
		"glovar2 = \"truc bidule\"\n"
		"\n"
		"[section1] # One section\n"
		"var1 = \"one value\"\n"
		" \n"
		"var2\n"
		"\n"
		"[section2]\n"
		"var1 = other value\n"
		"var toto";

	GenericConfiguration conf;
	conf.parseFromString(src);

	CPPUNIT_ASSERT_MESSAGE("Cannot find a global section", conf.sections.find("") != conf.sections.end() );
	CPPUNIT_ASSERT_MESSAGE("Cannot find global section's glovar1 variable", conf.sections[""]["glovar1"].values.front() == "toto" );
	CPPUNIT_ASSERT_MESSAGE("Cannot find global section's glovar2 variable", conf.sections[""]["glovar2"].values.front() == "truc bidule" );

	CPPUNIT_ASSERT_MESSAGE("Cannot find section1", conf.sections.find("section1") != conf.sections.end() );
	CPPUNIT_ASSERT_MESSAGE("Cannot find section1's var1 variable", conf.sections["section1"]["var1"].values.front() == "one value" );
	CPPUNIT_ASSERT_MESSAGE("Cannot find section1's var2 variable", conf.sections["section1"]["var2"].values.size() == 0 );

	CPPUNIT_ASSERT_MESSAGE("Cannot find section2", conf.sections.find("section2") != conf.sections.end() );
	CPPUNIT_ASSERT_MESSAGE("Cannot find section2's var1 variable", conf.sections["section2"]["var1"].values.front() == "other" );
	CPPUNIT_ASSERT_MESSAGE("Cannot find section2's var1 variable", *(++(conf.sections["section2"]["var1"].values.begin())) == "value" );
	CPPUNIT_ASSERT_MESSAGE("Cannot find section2's var variable", conf.sections["section2"]["var"].values.front() == "toto" );

}

void NutConfTest::testUpsmonConfigParser()
{
	static const char* src =
		"RUN_AS_USER nutmon\n"
		"MONITOR myups@bigserver 1 monmaster blah master\n"
		"MONITOR su700@server.example.com 1 upsmon secretpass slave\n"
		"MONITOR myups@localhost 1 upsmon pass master\n"
		"MINSUPPLIES 1\n"
		"\n"
		"# MINSUPPLIES 25\n"
		"SHUTDOWNCMD \"/sbin/shutdown -h +0\"\n"
		"NOTIFYCMD /usr/local/ups/bin/notifyme\n"
		"POLLFREQ 30\n"
		"POLLFREQALERT 5\n"
		"HOSTSYNC 15\n"
		"DEADTIME 15\n"
		"POWERDOWNFLAG /etc/killpower\n"
		"NOTIFYMSG ONLINE \"UPS %s on line power\"\n"
		"NOTIFYFLAG LOWBATT SYSLOG+WALL\n"
		"RBWARNTIME 43200\n"
		"NOCOMMWARNTIME 300\n"
		"FINALDELAY 5"
		;

	UpsmonConfiguration conf;
	conf.parseFromString(src);

	CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find RUN_AS_USER 'nutmon'", string("nutmon"), *conf.runAsUser);
	CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find MINSUPPLIES 1", 1u, *conf.minSupplies);
	CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find SHUTDOWNCMD '/sbin/shutdown -h +0'", string("/sbin/shutdown -h +0"), *conf.shutdownCmd);
	CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find NOTIFYCMD '/usr/local/ups/bin/notifyme'", string("/usr/local/ups/bin/notifyme"), *conf.notifyCmd);
	CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find POWERDOWNFLAG '/etc/killpower'", string("/etc/killpower"), *conf.powerDownFlag);
	CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find POLLFREQ 30", 30u, *conf.pollFreq);
	CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find POLLFREQALERT 5", 5u, *conf.pollFreqAlert);
	CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find HOSTSYNC 15", 15u, *conf.hostSync);
	CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find DEADTIME 15", 15u, *conf.deadTime);
	CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find RBWARNTIME 43200", 43200u, *conf.rbWarnTime);
	CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find NOCOMMWARNTIME 300", 300u, *conf.noCommWarnTime);
	CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find FINALDELAY 5", 5u, *conf.finalDelay);

	CPPUNIT_ASSERT_MESSAGE("Find a NOTIFYFLAG ONLINE", !conf.notifyFlags[nut::UpsmonConfiguration::NOTIFY_ONLINE].set());
	CPPUNIT_ASSERT_MESSAGE("Cannot find a NOTIFYFLAG LOWBATT", conf.notifyFlags[nut::UpsmonConfiguration::NOTIFY_LOWBATT].set());
	CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find a NOTIFYFLAG LOWBATT SYSLOG+WALL", 3u, static_cast<unsigned int>(conf.notifyFlags[nut::UpsmonConfiguration::NOTIFY_LOWBATT]));


	CPPUNIT_ASSERT_MESSAGE("Find a NOTIFYMSG LOWBATT", !conf.notifyMessages[nut::UpsmonConfiguration::NOTIFY_LOWBATT].set());
	CPPUNIT_ASSERT_MESSAGE("Cannot find a NOTIFYMSG ONLINE", conf.notifyMessages[nut::UpsmonConfiguration::NOTIFY_ONLINE].set());
	CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find a NOTIFYMSG ONLINE \"UPS %s on line power\"", string("UPS %s on line power"), *conf.notifyMessages[nut::UpsmonConfiguration::NOTIFY_ONLINE]);
}


void NutConfTest::testMonitorRoles()
{
	static const struct {
		const char *role;
		bool primary;
	} cases[] = {
		{"master", true}, {"slave", false},
		{"primary", true}, {"secondary", false},
		{"MaStEr", true}, {"sLaVe", false},
		{"PrImArY", true}, {"SECONDARY", false}
	};

	for (const auto &entry : cases) {
		UpsmonConfiguration conf;
		conf.parseFromString(std::string("MONITOR ups@localhost 1 fixture dummy ") + entry.role + "\n");
		NutMemory stream;
		std::string saved;
		CPPUNIT_ASSERT(conf.writeTo(stream));
		CPPUNIT_ASSERT_EQUAL(NutStream::NUTS_OK, stream.getString(saved));
		const std::string expected = std::string("MONITOR ups@localhost 1 fixture dummy ")
			+ (entry.primary ? "primary\n" : "secondary\n");
		CPPUNIT_ASSERT_EQUAL_MESSAGE(entry.role, expected, saved);
	}
}


void NutConfTest::testMonitorDestinations()
{
	// upsmon distinguishes these names even when their endpoints coincide.
	const std::string input =
		"MONITOR rack 2 fixture dummy primary\n"
		"MONITOR rack@localhost 1 fixture dummy secondary\n"
		"MONITOR rack@rack 3 fixture dummy primary\n"
		"MONITOR \"v6@[::1]:4555\" 1 fixture dummy secondary\n"
		"MONITOR remote@server:4555 4 fixture dummy secondary\n";
	UpsmonConfiguration conf;
	conf.parseFromString(input);
	CPPUNIT_ASSERT_EQUAL(size_t(5), conf.monitors.size());
	CPPUNIT_ASSERT_EQUAL(std::string("rack"), conf.monitors.front().upsname);
	CPPUNIT_ASSERT(conf.monitors.front().hostname.empty());
	CPPUNIT_ASSERT_EQUAL(std::string("server"), conf.monitors.back().hostname);
	CPPUNIT_ASSERT_EQUAL(uint16_t(4555), conf.monitors.back().port);

	NutMemory stream;
	std::string saved;
	CPPUNIT_ASSERT(conf.writeTo(stream));
	CPPUNIT_ASSERT_EQUAL(NutStream::NUTS_OK, stream.getString(saved));
	CPPUNIT_ASSERT_EQUAL(input, saved);

	// An invalid entry must not become a valid local monitor.
	for (const auto &system : {"rack@", "rack:4555"}) {
		UpsmonConfiguration invalid;
		CPPUNIT_ASSERT_THROW(invalid.parseFromString(std::string("MONITOR ") + system
			+ " 1 fixture dummy primary\n"), std::invalid_argument);
	}

	// Valid in upsmon, but the nutconf lexer splits the unquoted address.
	// Refuse a lossy rewrite. The quoted form above must keep working.
	UpsmonConfiguration unquoted;
	CPPUNIT_ASSERT_THROW(unquoted.parseFromString(
		"MONITOR v6@[::1]:4555 1 fixture dummy primary\n"), std::invalid_argument);

	NutMemory invalid;
	conf.monitors.front().port = 4555;
	CPPUNIT_ASSERT(!conf.writeTo(invalid));
	CPPUNIT_ASSERT_EQUAL(NutStream::NUTS_OK, invalid.getString(saved));
	CPPUNIT_ASSERT(saved.empty());
}


void NutConfTest::testNutConfConfigParser()
{
	static const char* src =
		"\n\nMODE=standalone\n";

	NutConfiguration conf;
	conf.parseFromString(src);

	CPPUNIT_ASSERT_MESSAGE("Cannot find a MODE", conf.mode.set());
	CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find a MODE=standalone", nut::NutConfiguration::MODE_STANDALONE, *conf.mode);
}

void NutConfTest::testUpsdPolicyOptions()
{
	const std::string tlsOn("DISABLE_WEAK_SSL 1\n"), tlsOff("DISABLE_WEAK_SSL 0\n");
	const std::string listenOn("ALLOW_NOT_ALL_LISTENERS 1\n"), listenOff("ALLOW_NOT_ALL_LISTENERS 0\n");
	const struct {
		const char *input;
		std::string tls, listeners;
	} cases[] = {
		{"DISABLE_WEAK_SSL yes\nALLOW_NOT_ALL_LISTENERS no\n", tlsOn, listenOff},
		{"ALLOW_NOT_ALL_LISTENERS no\nDISABLE_WEAK_SSL yes\n", tlsOn, listenOff},
		{"DISABLE_WEAK_SSL off\nALLOW_NOT_ALL_LISTENERS on\n", tlsOff, listenOn},
		{"ALLOW_NOT_ALL_LISTENERS TrUe\nDISABLE_WEAK_SSL OFF\n", tlsOff, listenOn},
		{"DISABLE_WEAK_SSL YeS\n", tlsOn, ""},
		{"DISABLE_WEAK_SSL 0\n", tlsOff, ""},
		{"ALLOW_NOT_ALL_LISTENERS 2\n", "", listenOn},
		{"DISABLE_WEAK_SSL true\nDISABLE_WEAK_SSL maybe\n", tlsOn, ""},
		{"ALLOW_NOT_ALL_LISTENERS false\nALLOW_NOT_ALL_LISTENERS ok\n", "", listenOff},
		{"DISABLE_WEAK_SSL ok\nALLOW_NOT_ALL_LISTENERS maybe\n", "", ""}
	};

	for (const auto &entry : cases) {
		UpsdConfiguration conf;
		NutMemory stream;
		std::string saved;
		conf.parseFromString(entry.input);
		CPPUNIT_ASSERT(conf.writeTo(stream));
		CPPUNIT_ASSERT_EQUAL(NutStream::NUTS_OK, stream.getString(saved));
		// The directives are independent; either output order is valid.
		CPPUNIT_ASSERT_MESSAGE(entry.input, saved == entry.tls + entry.listeners
			|| saved == entry.listeners + entry.tls);
	}
}


void NutConfTest::testUpsdConfigParser()
{
	static const char* src =
		"MAXAGE 15\n"
		"STATEPATH /var/run/nut\n"
		"LISTEN 127.0.0.1 3493\n"
		"LISTEN ::1 3493\n"
		"MAXCONN 1024\n"
		"CERTFILE /home/toto/cert.file"
		;

	UpsdConfiguration conf;
	conf.parseFromString(src);

	CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find MAXAGE 15", 15u, *conf.maxAge);
	CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find MAXCONN 1024", 1024u, *conf.maxConn);
	CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find STATEPATH /var/run/nut", string("/var/run/nut"), *conf.statePath);
	CPPUNIT_ASSERT_EQUAL_MESSAGE("Cannot find CERTFILE /home/toto/cert.file", string("/home/toto/cert.file"), *conf.certFile);

	// Find Listen 127.0.0.1 3493
	{
		typedef std::list<UpsdConfiguration::Listen> ListenList;
		UpsdConfiguration::Listen listen = {"127.0.0.1", 3493};
		ListenList::const_iterator it = find(conf.listens.begin(), conf.listens.end(), listen);
		CPPUNIT_ASSERT_MESSAGE("LISTEN 127.0.0.1 3493", it != conf.listens.end());
	}

	// Find Listen ::1 3493
	{
		typedef std::list<UpsdConfiguration::Listen> ListenList;
		UpsdConfiguration::Listen listen = {"::1", 3493};
		ListenList::const_iterator it = find(conf.listens.begin(), conf.listens.end(), listen);
		CPPUNIT_ASSERT_MESSAGE("LISTEN ::1 3493", it != conf.listens.end());
	}

	/* Both spellings must survive a read/write/read cycle as the same listener. */
	static const struct {
		const char *input;
		const char *host;
		uint16_t port;
	} listens[] = {
		{"127.0.0.1:43493", "127.0.0.1", 43493},
		{"host-name.example:0043493", "host-name.example", 43493},
		{"*:43493", "*", 43493},
		{"[::1]:43493", "::1", 43493},
		{"[::1] 43493", "[::1]", 43493},
		{"[fe80::1%lo]:43493", "fe80::1%lo", 43493},
		{"[::ffff:127.0.0.1]:43493", "::ffff:127.0.0.1", 43493},
		{":::43493", "::", 43493},
		{"2001:db8:::43493", "2001:db8::", 43493},
		{"localhost:0", "localhost", 0},
		{"localhost:65535", "localhost", 65535},
		{"::1 43493", "::1", 43493},
		{"127.0.0.1 43493", "127.0.0.1", 43493}
	};
	for (size_t i = 0; i < sizeof(listens) / sizeof(listens[0]); i++) {
		UpsdConfiguration parsed, reparsed;
		NutMemory stream;
		parsed.parseFromString(std::string("LISTEN ") + listens[i].input + " # listener\n");
		CPPUNIT_ASSERT_EQUAL_MESSAGE(listens[i].input, size_t(1), parsed.listens.size());
		CPPUNIT_ASSERT_EQUAL(std::string(listens[i].host), parsed.listens.front().address);
		CPPUNIT_ASSERT(parsed.listens.front().port.set());
		CPPUNIT_ASSERT_EQUAL(listens[i].port, *parsed.listens.front().port);
		CPPUNIT_ASSERT(parsed.writeTo(stream));
		CPPUNIT_ASSERT(reparsed.parseFrom(stream));
		CPPUNIT_ASSERT(parsed.listens == reparsed.listens);
	}
	static const char *bare[] = {"localhost", "::", "::1", "[::1]", "::3493", "2001:db8::1:3493", "fe80::1%lo"};
	for (size_t i = 0; i < sizeof(bare) / sizeof(bare[0]); i++) {
		UpsdConfiguration parsed;
		parsed.parseFromString(std::string("LISTEN ") + bare[i] + "\n");
		CPPUNIT_ASSERT_EQUAL(size_t(1), parsed.listens.size());
		CPPUNIT_ASSERT_EQUAL(std::string(bare[i]), parsed.listens.front().address);
		CPPUNIT_ASSERT(!parsed.listens.front().port.set());
	}
	static const char *invalid[] = {
		"localhost:", ":43493", "localhost:65536", "localhost:+1", "localhost:-1",
		"localhost:1x", "localhost:nut", "localhost:9999999999999999999999",
		"[::1]:", "[::1", "[::1]x:43493", "[]:43493", "[localhost]:43493",
		"[::1]]:43493", ":::1x", "::::43493", "::1:::43493",
		"localhost:43493 43494", "[::1]:43493 43494"
	};
	for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
		UpsdConfiguration parsed;
		CPPUNIT_ASSERT_THROW(parsed.parseFromString(std::string("LISTEN ") + invalid[i] + "\n"), std::invalid_argument);
	}

}

#include "cppunit-warnings-end.h"
