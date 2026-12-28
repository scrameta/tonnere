---------------------------------------------------------------------------
-- Brings a reset from a slower, related clock into a fast clock domain.
--
-- The reset spreads over the chip on a global net, which takes longer than
-- one period of the 224 MHz clock. Registers in that domain could then leave
-- reset on different clocks. Here only one register has to catch it, and the
-- registers behind it get a local copy that is launched by their own clock.
--
-- Use one per block, so the copy stays close to the registers it resets.
-- The reset follows RESET_N two clocks later, both ways. It is active at
-- power up, before the clock runs.
---------------------------------------------------------------------------
LIBRARY ieee;
USE ieee.std_logic_1164.all;

ENTITY reset_release IS
PORT
(
	CLK : IN STD_LOGIC;
	RESET_N : IN STD_LOGIC;
	RESET_N_OUT : OUT STD_LOGIC
);
END reset_release;

ARCHITECTURE vhdl OF reset_release IS
	signal reset_n_next : std_logic_vector(1 downto 0);
	signal reset_n_reg : std_logic_vector(1 downto 0) := (others=>'0');

	-- A global net would add the delay that this is here to avoid.
	attribute altera_attribute : string;
	attribute altera_attribute of reset_n_reg : signal is "-name GLOBAL_SIGNAL OFF";
BEGIN
	process(clk)
	begin
		if (clk'event and clk='1') then
			reset_n_reg <= reset_n_next;
		end if;
	end process;

	reset_n_next <= RESET_N&reset_n_reg(1);

	RESET_N_OUT <= reset_n_reg(0);
END vhdl;
