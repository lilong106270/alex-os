#!/usr/bin/bash
echo == perl-probe
/usr/bin/perl -v | head -2
/usr/bin/perl -e 'print "PERL-HELLO-42\n"'
/usr/bin/perl -Mstrict -Mwarnings -e 'my %h = (a => 6, b => 7); print "PERL-STRICT-OK ", $h{a} * $h{b}, "\n"'
cat > /tmp/plscript.pl <<'PLEOF'
use strict; use warnings;
my @nums = (1..5);
my $sum = 0; $sum += $_ for @nums;
my $text = "alex-42-test";
$text =~ s/(\d+)/[$1]/;
open(my $fh, ">", "/tmp/plout.txt") or die "open: $!";
print $fh "PERL-FILE-OK\n";
close($fh);
print "PERL-SCRIPT-SUM-$sum-TEXT-$text\n";
my $out = `echo PERL-BACKTICK-OK`;
print $out;
print "PERL-SCRIPT-DONE\n";
PLEOF
/usr/bin/perl /tmp/plscript.pl
cat /tmp/plout.txt
echo PERL-DONE
