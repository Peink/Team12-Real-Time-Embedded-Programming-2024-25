.PHONY: all arm test depends install run clean

all: arm

arm test depends install run:
	bash ./build.sh $@

clean:
	$(RM) -r -- build/arm build/tests
