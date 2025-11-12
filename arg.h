#ifndef ARG_H
#define ARG_H

extern char *argv0;
extern char *argf_;

#define ARGBEGIN for (argv0 = *argv, argv++, argc--;	\
		argv[0] && argv[0][0] == '-' && argv[0][1];	\
		argc--, argv++) {					\
	char argc_;							\
	char *argv0_ = &argv[0][1];				\
	if (argv0_[0] == '-' && argv0_[1] == '\0') {	\
		argv++; argc--; break;				\
	}								\
	if (argv0_[0] == '-' && argv0_[1] == '-' && argv0_[2] == '\0') { \
		argv++; argc--; break;				\
	}								\
	while ((argc_ = *argv0_++))					\
	switch (argc_)

#define ARGEND	}}

#define ARGC()	argc_

#define ARGF()	(*argv0_ ? argv0_ : argv[1] ? (argc--, *++argv) : (char *)0)

#define EARGF(x)	((argf_ = ARGF()) ? argf_ : (usage(x), (char *)0))

#endif /* ARG_H */
